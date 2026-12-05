/* BiosStateRollbackDxe
 *
 * DXE-side half of BiosStateRollback (x86_64 runtime driver).
 * Injected over UsbOcUpdateDxeNeonCityEPRP (EF0E795C-749A-4B41-B994-7DDC6B594388).
 *
 * Runs at DXE dispatch (only reached when MRC trained memory successfully):
 *   1. If PEI set RTC_REG_PENDING == RTC_PENDING_GOLDEN (1), commits
 *      `BslRollbackGolden` back into NVRAM permanently.
 *      If PEI set RTC_REG_PENDING == RTC_PENDING_FACTORY (2), commits
 *      `BslFactoryDefaults` back into NVRAM permanently.
 *   2. If `BslFactoryDefaults` does not yet exist (first clean boot after
 *      flashing), snapshots the clean patched BIOS defaults into it.
 *   3. Snapshots current working variables into `BslRollbackGolden`.
 *   4. Sets RTC_REG_DONE = 1 so the PEI watchdog resets its hang counter.
 */

#include "rollback.h"

#define GOLDEN_CAPACITY (32U * 1024U)
#define MAX_VAR_NAME_CHARS 64U

typedef EFI_STATUS (EFIAPI *EFI_GET_VARIABLE)(
    IN CHAR16 *VariableName,
    IN EFI_GUID *VendorGuid,
    OUT UINT32 *Attributes,
    IN OUT UINTN *DataSize,
    OUT VOID *Data
);

typedef EFI_STATUS (EFIAPI *EFI_SET_VARIABLE)(
    IN CHAR16 *VariableName,
    IN EFI_GUID *VendorGuid,
    IN UINT32 Attributes,
    IN UINTN DataSize,
    IN VOID *Data
);

typedef struct {
    EFI_TABLE_HEADER Hdr;
    VOID *GetTime;
    VOID *SetTime;
    VOID *GetWakeupTime;
    VOID *SetWakeupTime;
    VOID *SetVirtualAddressMap;
    VOID *ConvertPointer;
    EFI_GET_VARIABLE GetVariable;
    VOID *GetNextVariableName;
    EFI_SET_VARIABLE SetVariable;
} EFI_RUNTIME_SERVICES;

typedef struct {
    EFI_TABLE_HEADER Hdr;
    CHAR16 *FirmwareVendor;
    UINT32 FirmwareRevision;
    EFI_HANDLE ConsoleInHandle;
    VOID *ConIn;
    EFI_HANDLE ConsoleOutHandle;
    VOID *ConOut;
    EFI_HANDLE StandardErrorHandle;
    VOID *StdErr;
    EFI_RUNTIME_SERVICES *RuntimeServices;
    VOID *BootServices;
} EFI_SYSTEM_TABLE;

static CHAR16 gGoldenName[] = L"BslRollbackGolden";
static CHAR16 gFactoryName[] = L"BslFactoryDefaults";
static EFI_GUID gGoldenGuid = GOLDEN_VENDOR_GUID;

#if defined(DEBUG_POST)
static inline VOID PostCode(UINT8 Code) {
    __asm__ volatile ("outb %0, %1" : : "a"(Code), "Nd"((UINT16)0x80) : "memory");
}
#else
#define PostCode(Code) ((VOID)0)
#endif

static UINT8 gSnapshotBuf[GOLDEN_CAPACITY];

static VOID RtcInit(VOID) {
    if (RtcRead(RTC_REG_MAGIC) != RTC_MAGIC_VALUE) {
        RtcWrite(RTC_REG_MAGIC, RTC_MAGIC_VALUE);
        RtcWrite(RTC_REG_COUNTER, 0);
        RtcWrite(RTC_REG_DONE, 0);
        RtcWrite(RTC_REG_PENDING, RTC_PENDING_NONE);
    }
}

static UINTN ReadSnapshot(EFI_RUNTIME_SERVICES *RT, CHAR16 *VarName) {
    UINTN DataSize = 0;
    UINT32 Attributes = 0;
    EFI_STATUS Status;

    Status = RT->GetVariable(VarName, &gGoldenGuid, &Attributes, &DataSize, 0);
    if (Status != EFI_BUFFER_TOO_SMALL || DataSize > GOLDEN_CAPACITY) return 0;
    Status = RT->GetVariable(VarName, &gGoldenGuid, &Attributes, &DataSize, gSnapshotBuf);
    if (Status != EFI_SUCCESS) return 0;
    if (DataSize < sizeof(ROLLBACK_HEADER)) return 0;
    {
        ROLLBACK_HEADER *Hdr = (ROLLBACK_HEADER *)gSnapshotBuf;
        if (Hdr->Magic != ROLLBACK_MAGIC || Hdr->Version != 1 || Hdr->TotalSize > DataSize) {
            return 0;
        }
        return Hdr->TotalSize;
    }
}

static UINT8 VariableExists(EFI_RUNTIME_SERVICES *RT, CHAR16 *VarName) {
    UINTN DataSize = 0;
    UINT32 Attributes = 0;
    EFI_STATUS Status = RT->GetVariable(VarName, &gGoldenGuid, &Attributes, &DataSize, 0);
    return (Status == EFI_BUFFER_TOO_SMALL || Status == EFI_SUCCESS) ? 1 : 0;
}

static UINTN CommitSnapshot(EFI_RUNTIME_SERVICES *RT, CHAR16 *VarName) {
    UINTN SnapshotSize = ReadSnapshot(RT, VarName);
    UINTN Offset;
    UINTN Restored = 0;
    CHAR16 NameBuf[MAX_VAR_NAME_CHARS];

    if (SnapshotSize == 0) return 0;
    Offset = sizeof(ROLLBACK_HEADER);
    while (Offset < SnapshotSize) {
        ROLLBACK_ENTRY *Entry;
        UINT8 *NameBytesPtr;
        UINT8 *Data;
        UINTN NameChars;

        if (Offset + sizeof(*Entry) > SnapshotSize) break;
        Entry = (ROLLBACK_ENTRY *)(gSnapshotBuf + Offset);
        if ((Entry->NameBytes & 1) != 0 || Entry->NameBytes > SnapshotSize - Offset - sizeof(*Entry)) {
            break;
        }
        NameBytesPtr = gSnapshotBuf + Offset + sizeof(*Entry);
        if (Entry->DataBytes > SnapshotSize - Offset - sizeof(*Entry) - Entry->NameBytes) {
            break;
        }
        Data = NameBytesPtr + Entry->NameBytes;
        NameChars = Entry->NameBytes / sizeof(CHAR16);
        if (NameChars > 0 && NameChars < MAX_VAR_NAME_CHARS) {
            CopyBytes(NameBuf, NameBytesPtr, Entry->NameBytes);
            NameBuf[NameChars] = 0;
            RT->SetVariable(NameBuf, &Entry->Guid, Entry->Attributes, Entry->DataBytes, Data);
            Restored++;
        }
        Offset += sizeof(*Entry) + Entry->NameBytes + Entry->DataBytes;
    }
    return Restored;
}

static EFI_STATUS SaveSnapshot(EFI_RUNTIME_SERVICES *RT, CHAR16 *VarName) {
    ROLLBACK_HEADER *Header = (ROLLBACK_HEADER *)gSnapshotBuf;
    UINTN Position = sizeof(*Header);
    UINTN Index;

    ZeroBytes(gSnapshotBuf, sizeof(gSnapshotBuf));
    Header->Magic = ROLLBACK_MAGIC;
    Header->Version = 1;

    for (Index = 0; Index < ARRAY_COUNT(gRollbackVars); Index++) {
        ROLLBACK_ENTRY *Entry;
        UINTN NameBytes = StringBytes(gRollbackVars[Index].Name);
        UINTN DataBytes = 0;
        UINT32 Attributes = 0;
        EFI_STATUS Status;

        Status = RT->GetVariable(
            (CHAR16 *)gRollbackVars[Index].Name,
            (EFI_GUID *)&gRollbackVars[Index].Guid,
            &Attributes,
            &DataBytes,
            0
        );
        if (Status != EFI_BUFFER_TOO_SMALL) continue;
        if (Position + sizeof(*Entry) + NameBytes + DataBytes > GOLDEN_CAPACITY) break;

        Status = RT->GetVariable(
            (CHAR16 *)gRollbackVars[Index].Name,
            (EFI_GUID *)&gRollbackVars[Index].Guid,
            &Attributes,
            &DataBytes,
            gSnapshotBuf + Position + sizeof(*Entry) + NameBytes
        );
        if (Status != EFI_SUCCESS) continue;

        Entry = (ROLLBACK_ENTRY *)(gSnapshotBuf + Position);
        CopyBytes(&Entry->Guid, &gRollbackVars[Index].Guid, sizeof(Entry->Guid));
        Entry->Attributes = Attributes;
        Entry->NameBytes = (UINT32)NameBytes;
        Entry->DataBytes = (UINT32)DataBytes;
        CopyBytes(gSnapshotBuf + Position + sizeof(*Entry), gRollbackVars[Index].Name, NameBytes);
        Position += sizeof(*Entry) + NameBytes + DataBytes;
        Header->EntryCount++;
    }

    Header->TotalSize = (UINT32)Position;
    return RT->SetVariable(
        VarName,
        &gGoldenGuid,
        EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
        Position,
        gSnapshotBuf
    );
}

EFI_STATUS EFIAPI RollbackDxeEntry(IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable) {
    EFI_RUNTIME_SERVICES *RT = SystemTable->RuntimeServices;
    UINT8 Pending;

    (void)ImageHandle;
    PostCode(0xE3);
    RtcInit();

    Pending = RtcRead(RTC_REG_PENDING);
    if (Pending == RTC_PENDING_FACTORY) {
        CommitSnapshot(RT, gFactoryName);
        RtcWrite(RTC_REG_PENDING, RTC_PENDING_NONE);
        PostCode(0xE4);
    } else if (Pending == RTC_PENDING_GOLDEN) {
        CommitSnapshot(RT, gGoldenName);
        RtcWrite(RTC_REG_PENDING, RTC_PENDING_NONE);
        PostCode(0xE4);
    }

    /* Record immutable clean factory defaults on the very first clean boot. */
    if (!VariableExists(RT, gFactoryName)) {
        SaveSnapshot(RT, gFactoryName);
    }

    SaveSnapshot(RT, gGoldenName);
    RtcWrite(RTC_REG_DONE, 1);
    PostCode(0xE5);

    return EFI_SUCCESS;
}
