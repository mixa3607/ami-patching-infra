#include "bridge.h"

#define BSL_STATE_CAPACITY (32U * 1024U)
#define BSL_REQUEST_CAPACITY (4U * 1024U)
#define BSL_RESULT_CAPACITY (4U * 1024U)
#define BSL_WORK_CAPACITY (16U * 1024U)

typedef struct {
    CHAR16 *Name;
    EFI_GUID Guid;
} VARIABLE_TARGET;

static CHAR16 gStateName[] = L"BiosStateLabState";
static CHAR16 gRequestName[] = L"BiosStateLabRequest";
static CHAR16 gResultName[] = L"BiosStateLabResult";
static EFI_GUID gBridgeGuid = EFI_GUID_INIT(
    0x3f143cec, 0x91e2, 0x4b9a, 0x90, 0xf3, 0xce, 0x93, 0x55, 0x6a, 0x1d, 0x42
);

static VARIABLE_TARGET gTargets[] = {
    { L"Setup", EFI_GUID_INIT(0xec87d643, 0xeba4, 0x4bb5, 0xa1, 0xe5, 0x3f, 0x3e, 0x36, 0xb2, 0x0d, 0xa9) },
    { L"ServerSetup", EFI_GUID_INIT(0x01239999, 0xfc0e, 0x4b6e, 0x9e, 0x79, 0xd5, 0x4d, 0x5d, 0xb6, 0xcd, 0x20) },
    { L"IntelSetup", EFI_GUID_INIT(0xec87d643, 0xeba4, 0x4bb5, 0xa1, 0xe5, 0x3f, 0x3e, 0x36, 0xb2, 0x0d, 0xa9) },
    { L"PchSetup", EFI_GUID_INIT(0x4570b7f1, 0xade8, 0x4943, 0x8d, 0xc3, 0x40, 0x64, 0x72, 0x84, 0x23, 0x84) },
    { L"FpgaSocketConfig", EFI_GUID_INIT(0x75839b0b, 0x0a99, 0x4233, 0x8a, 0xa4, 0x38, 0x66, 0xf6, 0xce, 0xf4, 0xb3) },
    { L"SocketIioConfig", EFI_GUID_INIT(0xdd84017e, 0x7f52, 0x48f9, 0xb1, 0x6e, 0x50, 0xed, 0x9e, 0x0d, 0xbe, 0x27) },
    { L"SocketCommonRcConfig", EFI_GUID_INIT(0x4402ca38, 0x808f, 0x4279, 0xbc, 0xec, 0x5b, 0xaf, 0x8d, 0x59, 0x09, 0x2f) },
    { L"SocketMpLinkConfig", EFI_GUID_INIT(0x2b9b22de, 0x2ad4, 0x4abc, 0x95, 0x7d, 0x5f, 0x18, 0xc5, 0x04, 0xa0, 0x5c) },
    { L"SocketMemoryConfig", EFI_GUID_INIT(0x98cf19ed, 0x4109, 0x4681, 0xb7, 0x9d, 0x91, 0x96, 0x75, 0x7c, 0x78, 0x24) },
    { L"SocketPowerManagementConfig", EFI_GUID_INIT(0xa1047342, 0xbdba, 0x4dae, 0xa6, 0x7a, 0x40, 0x97, 0x9b, 0x65, 0xc7, 0xf8) },
    { L"SocketProcessorCoreConfig", EFI_GUID_INIT(0x07013588, 0xc789, 0x4e12, 0xa7, 0xc3, 0x88, 0xfa, 0xfa, 0xe7, 0x9f, 0x7c) },
    { L"MemBootHealthConfig", EFI_GUID_INIT(0xacd56900, 0xdefc, 0x4127, 0xde, 0x12, 0x32, 0xa0, 0xd2, 0x69, 0x46, 0x2f) },
};

/* --- Rollback DXE state (shared with BiosStateRollbackPei via upper CMOS 0x72/0x73) --- */
#define ROLLBACK_RTC_INDEX   0x72
#define ROLLBACK_RTC_DATA    0x73
#define ROLLBACK_REG_MAGIC   0x78
#define ROLLBACK_REG_COUNTER 0x79
#define ROLLBACK_REG_DONE    0x7A
#define ROLLBACK_REG_PENDING 0x7B
#define ROLLBACK_RTC_MAGIC   0xA5
#define ROLLBACK_PEND_NONE   0
#define ROLLBACK_PEND_GOLDEN 1
#define ROLLBACK_PEND_FACT   2
#define ROLLBACK_HDR_MAGIC   0x4C425242U /* 'BRLB' */
#define ROLLBACK_MAX_NAME    64U

#pragma pack(push, 1)
typedef struct {
    UINT32 Magic;
    UINT32 Version;
    UINT32 EntryCount;
    UINT32 TotalSize;
} BSL_ROLLBACK_HEADER;

typedef struct {
    EFI_GUID Guid;
    UINT32 Attributes;
    UINT32 NameBytes;
    UINT32 DataBytes;
} BSL_ROLLBACK_ENTRY;
#pragma pack(pop)

static CHAR16 gGoldenName[] = L"BslRollbackGolden";
static CHAR16 gFactoryName[] = L"BslFactoryDefaults";
static EFI_GUID gRollbackGuid = EFI_GUID_INIT(
    0x2ad85717, 0x6422, 0x46e7, 0x9d, 0x3f, 0xa4, 0xe2, 0xf8, 0xd2, 0x78, 0xd9
);

static inline UINT8 RollbackRtcRead(UINT8 Reg) {
    UINT8 Value;
    __asm__ volatile ("outb %0, %1" : : "a"(Reg), "Nd"((UINT16)ROLLBACK_RTC_INDEX) : "memory");
    __asm__ volatile ("inb %1, %0" : "=a"(Value) : "Nd"((UINT16)ROLLBACK_RTC_DATA) : "memory");
    return Value;
}

static inline VOID BridgeOutB(UINT16 Port, UINT8 Value) {
    __asm__ volatile ("outb %0, %1" : : "a"(Value), "Nd"(Port) : "memory");
}

static inline VOID RollbackRtcWrite(UINT8 Reg, UINT8 Value) {
    __asm__ volatile ("outb %0, %1" : : "a"(Reg), "Nd"((UINT16)ROLLBACK_RTC_INDEX) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"(Value), "Nd"((UINT16)ROLLBACK_RTC_DATA) : "memory");
}

static UINT8 gState[BSL_STATE_CAPACITY];
static UINT8 gRequest[BSL_REQUEST_CAPACITY];
static UINT8 gResult[BSL_RESULT_CAPACITY];
static UINT8 gWork[BSL_WORK_CAPACITY];

static VOID CopyBytes(VOID *Destination, CONST VOID *Source, UINTN Count) {
    UINT8 *DestinationBytes = Destination;
    CONST UINT8 *SourceBytes = Source;
    while (Count-- != 0) *DestinationBytes++ = *SourceBytes++;
}

static VOID ZeroBytes(VOID *Destination, UINTN Count) {
    UINT8 *Bytes = Destination;
    while (Count-- != 0) *Bytes++ = 0;
}

static UINTN StringBytes(CONST CHAR16 *String) {
    UINTN Length = 0;
    while (String[Length] != 0) Length++;
    return Length * sizeof(CHAR16);
}

static UINT8 EqualBytes(CONST VOID *Left, CONST VOID *Right, UINTN Count) {
    CONST UINT8 *LeftBytes = Left;
    CONST UINT8 *RightBytes = Right;
    while (Count-- != 0) {
        if (*LeftBytes++ != *RightBytes++) return 0;
    }
    return 1;
}

static VARIABLE_TARGET *FindTarget(CONST EFI_GUID *Guid, CONST UINT8 *Name, UINTN NameBytes) {
    UINTN Index;
    for (Index = 0; Index < sizeof(gTargets) / sizeof(gTargets[0]); Index++) {
        if (NameBytes == StringBytes(gTargets[Index].Name) &&
            EqualBytes(Guid, &gTargets[Index].Guid, sizeof(*Guid)) &&
            EqualBytes(Name, gTargets[Index].Name, NameBytes)) {
            return &gTargets[Index];
        }
    }
    return 0;
}

static VOID InitializeResult(BSL_RESULT_HEADER *Header) {
    ZeroBytes(gResult, sizeof(gResult));
    CopyBytes(Header->Magic, "BSLRES01", 8);
    Header->Version = 1;
    Header->TotalSize = sizeof(*Header);
    Header->OverallStatus = EFI_SUCCESS;
}

static VOID AddResult(BSL_RESULT_HEADER *Header, UINT32 RequestIndex, EFI_STATUS Status) {
    BSL_RESULT_ENTRY *Entry;
    if (Header->TotalSize + sizeof(*Entry) > sizeof(gResult)) {
        Header->OverallStatus = EFI_BUFFER_TOO_SMALL;
        return;
    }
    Entry = (BSL_RESULT_ENTRY *)(gResult + Header->TotalSize);
    Entry->RequestIndex = RequestIndex;
    Entry->Status = Status;
    Header->EntryCount++;
    Header->TotalSize += sizeof(*Entry);
    if (Status != EFI_SUCCESS && Header->OverallStatus == EFI_SUCCESS) Header->OverallStatus = Status;
}

static VOID ProcessRequest(EFI_RUNTIME_SERVICES *Runtime, UINT32 *OutResetFlags) {
    BSL_RESULT_HEADER *Result = (BSL_RESULT_HEADER *)gResult;
    UINTN RequestSize = 0;
    UINT32 RequestAttributes = 0;
    UINT32 RequestFlags = 0;
    UINT32 EntryCount = 0;
    EFI_STATUS Status;
    EFI_STATUS DeleteStatus;
    UINTN Position;
    UINT32 Index;

    *OutResetFlags = 0;
    Status = Runtime->GetVariable(gRequestName, &gBridgeGuid, &RequestAttributes, &RequestSize, 0);
    if (Status == EFI_NOT_FOUND) return;
    InitializeResult(Result);
    if (Status != EFI_BUFFER_TOO_SMALL || RequestSize > sizeof(gRequest)) {
        AddResult(Result, 0xFFFFFFFFU, Status == EFI_SUCCESS ? EFI_INVALID_PARAMETER : Status);
        goto publish;
    }
    Status = Runtime->GetVariable(gRequestName, &gBridgeGuid, &RequestAttributes, &RequestSize, gRequest);
    if (Status != EFI_SUCCESS || RequestSize < sizeof(BSL_REQUEST_HEADER)) {
        AddResult(Result, 0xFFFFFFFFU, Status == EFI_SUCCESS ? EFI_INVALID_PARAMETER : Status);
        goto publish;
    }

    {
        BSL_REQUEST_HEADER *Header = (BSL_REQUEST_HEADER *)gRequest;
        if (!EqualBytes(Header->Magic, "BSLREQ01", 8) || Header->Version != 1 ||
            Header->TotalSize != RequestSize || Header->TotalSize < sizeof(*Header) ||
            (Header->Flags & ~BSL_REQUEST_FLAGS_SUPPORTED) != 0) {
            AddResult(Result, 0xFFFFFFFFU, EFI_INVALID_PARAMETER);
            goto publish;
        }
        RequestFlags = Header->Flags;
        EntryCount = Header->EntryCount;
        Position = sizeof(*Header);
        for (Index = 0; Index < Header->EntryCount; Index++) {
            BSL_REQUEST_ENTRY *Entry;
            VARIABLE_TARGET *Target;
            UINTN TargetSize = 0;
            UINT32 TargetAttributes = 0;
            EFI_STATUS EntryStatus;
            if (Position + sizeof(*Entry) > Header->TotalSize) {
                AddResult(Result, Index, EFI_INVALID_PARAMETER);
                break;
            }
            Entry = (BSL_REQUEST_ENTRY *)(gRequest + Position);
            Position += sizeof(*Entry);
            if (Entry->NameBytes == 0 || (Entry->NameBytes & 1) != 0 || Entry->DataBytes == 0 ||
                Entry->NameBytes > Header->TotalSize - Position ||
                Entry->DataBytes > Header->TotalSize - Position - Entry->NameBytes) {
                AddResult(Result, Index, EFI_INVALID_PARAMETER);
                break;
            }
            Target = FindTarget(&Entry->Guid, gRequest + Position, Entry->NameBytes);
            Position += Entry->NameBytes;
            if (!Target) {
                AddResult(Result, Index, EFI_ACCESS_DENIED);
                Position += Entry->DataBytes;
                continue;
            }
            EntryStatus = Runtime->GetVariable(Target->Name, &Target->Guid, &TargetAttributes, &TargetSize, 0);
            if (EntryStatus != EFI_BUFFER_TOO_SMALL || TargetSize > sizeof(gWork) ||
                Entry->Offset > TargetSize || Entry->DataBytes > TargetSize - Entry->Offset) {
                AddResult(Result, Index, EntryStatus == EFI_BUFFER_TOO_SMALL ? EFI_BAD_BUFFER_SIZE : EntryStatus);
                Position += Entry->DataBytes;
                continue;
            }
            EntryStatus = Runtime->GetVariable(Target->Name, &Target->Guid, &TargetAttributes, &TargetSize, gWork);
            if (EntryStatus == EFI_SUCCESS) {
                if (TargetSize > sizeof(gWork) || Entry->Offset > TargetSize ||
                    Entry->DataBytes > TargetSize - Entry->Offset) {
                    EntryStatus = EFI_BAD_BUFFER_SIZE;
                } else {
                    CopyBytes(gWork + Entry->Offset, gRequest + Position, Entry->DataBytes);
                    EntryStatus = Runtime->SetVariable(Target->Name, &Target->Guid, TargetAttributes, TargetSize, gWork);
                }
            }
            AddResult(Result, Index, EntryStatus);
            Position += Entry->DataBytes;
        }
        if (Position != Header->TotalSize) AddResult(Result, 0xFFFFFFFFU, EFI_INVALID_PARAMETER);
    }

publish:
    /* Delete request BEFORE recording reset intent so a reset loop is impossible. */
    DeleteStatus = Runtime->SetVariable(gRequestName, &gBridgeGuid, 0, 0, 0);
    if ((RequestFlags & BSL_REQUEST_FLAGS_SUPPORTED) != 0 &&
        Result->OverallStatus == EFI_SUCCESS &&
        EntryCount > 0 &&
        DeleteStatus == EFI_SUCCESS) {
        Result->Flags |= BSL_RESULT_FLAG_DID_RESET;
        *OutResetFlags = RequestFlags;
    }
    Runtime->SetVariable(gResultName, &gBridgeGuid,
        EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
        Result->TotalSize, gResult);
}

static UINTN RollbackReadSnapshot(EFI_RUNTIME_SERVICES *Runtime, CHAR16 *VarName) {
    UINTN DataSize = 0;
    UINT32 Attributes = 0;
    EFI_STATUS Status;

    Status = Runtime->GetVariable(VarName, &gRollbackGuid, &Attributes, &DataSize, 0);
    if (Status != EFI_BUFFER_TOO_SMALL || DataSize > sizeof(gState)) return 0;
    Status = Runtime->GetVariable(VarName, &gRollbackGuid, &Attributes, &DataSize, gState);
    if (Status != EFI_SUCCESS || DataSize < sizeof(BSL_ROLLBACK_HEADER)) return 0;
    {
        BSL_ROLLBACK_HEADER *Hdr = (BSL_ROLLBACK_HEADER *)gState;
        if (Hdr->Magic != ROLLBACK_HDR_MAGIC || Hdr->Version != 1 || Hdr->TotalSize > DataSize) return 0;
        return Hdr->TotalSize;
    }
}

static UINT8 RollbackVarExists(EFI_RUNTIME_SERVICES *Runtime, CHAR16 *VarName) {
    UINTN DataSize = 0;
    UINT32 Attributes = 0;
    EFI_STATUS Status = Runtime->GetVariable(VarName, &gRollbackGuid, &Attributes, &DataSize, 0);
    return (Status == EFI_BUFFER_TOO_SMALL || Status == EFI_SUCCESS) ? 1 : 0;
}

static VOID RollbackCommitSnapshot(EFI_RUNTIME_SERVICES *Runtime, CHAR16 *VarName) {
    UINTN SnapshotSize = RollbackReadSnapshot(Runtime, VarName);
    UINTN Offset = sizeof(BSL_ROLLBACK_HEADER);
    CHAR16 NameBuf[ROLLBACK_MAX_NAME];

    if (SnapshotSize == 0) return;
    while (Offset < SnapshotSize) {
        BSL_ROLLBACK_ENTRY *Entry;
        UINT8 *NameBytesPtr;
        UINT8 *Data;
        UINTN NameChars;

        if (Offset + sizeof(*Entry) > SnapshotSize) break;
        Entry = (BSL_ROLLBACK_ENTRY *)(gState + Offset);
        if ((Entry->NameBytes & 1) != 0 || Entry->NameBytes > SnapshotSize - Offset - sizeof(*Entry)) break;
        NameBytesPtr = gState + Offset + sizeof(*Entry);
        if (Entry->DataBytes > SnapshotSize - Offset - sizeof(*Entry) - Entry->NameBytes) break;
        Data = NameBytesPtr + Entry->NameBytes;
        NameChars = Entry->NameBytes / sizeof(CHAR16);
        if (NameChars > 0 && NameChars < ROLLBACK_MAX_NAME) {
            CopyBytes(NameBuf, NameBytesPtr, Entry->NameBytes);
            NameBuf[NameChars] = 0;
            Runtime->SetVariable(NameBuf, &Entry->Guid, Entry->Attributes, Entry->DataBytes, Data);
        }
        Offset += sizeof(*Entry) + Entry->NameBytes + Entry->DataBytes;
    }
}

static VOID RollbackSaveSnapshot(EFI_RUNTIME_SERVICES *Runtime, CHAR16 *VarName) {
    BSL_ROLLBACK_HEADER *Header = (BSL_ROLLBACK_HEADER *)gState;
    UINTN Position = sizeof(*Header);
    UINTN Index;

    ZeroBytes(gState, sizeof(gState));
    Header->Magic = ROLLBACK_HDR_MAGIC;
    Header->Version = 1;

    for (Index = 0; Index < sizeof(gTargets) / sizeof(gTargets[0]); Index++) {
        BSL_ROLLBACK_ENTRY *Entry;
        UINTN NameBytes = StringBytes(gTargets[Index].Name);
        UINTN DataBytes = 0;
        UINT32 Attributes = 0;
        EFI_STATUS Status;

        Status = Runtime->GetVariable(gTargets[Index].Name, &gTargets[Index].Guid, &Attributes, &DataBytes, 0);
        if (Status != EFI_BUFFER_TOO_SMALL) continue;
        if (Position + sizeof(*Entry) + NameBytes + DataBytes > sizeof(gState)) break;

        Status = Runtime->GetVariable(
            gTargets[Index].Name,
            &gTargets[Index].Guid,
            &Attributes,
            &DataBytes,
            gState + Position + sizeof(*Entry) + NameBytes
        );
        if (Status != EFI_SUCCESS) continue;

        Entry = (BSL_ROLLBACK_ENTRY *)(gState + Position);
        CopyBytes(&Entry->Guid, &gTargets[Index].Guid, sizeof(Entry->Guid));
        Entry->Attributes = Attributes;
        Entry->NameBytes = (UINT32)NameBytes;
        Entry->DataBytes = (UINT32)DataBytes;
        CopyBytes(gState + Position + sizeof(*Entry), gTargets[Index].Name, NameBytes);
        Position += sizeof(*Entry) + NameBytes + DataBytes;
        Header->EntryCount++;
    }

    Header->TotalSize = (UINT32)Position;
    Runtime->SetVariable(
        VarName,
        &gRollbackGuid,
        EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
        Position,
        gState
    );
}

static VOID HandleRollbackDxe(EFI_RUNTIME_SERVICES *Runtime) {
    UINT8 Pending;

    if (RollbackRtcRead(ROLLBACK_REG_MAGIC) != ROLLBACK_RTC_MAGIC) {
        RollbackRtcWrite(ROLLBACK_REG_MAGIC, ROLLBACK_RTC_MAGIC);
        RollbackRtcWrite(ROLLBACK_REG_COUNTER, 0);
        RollbackRtcWrite(ROLLBACK_REG_DONE, 0);
        RollbackRtcWrite(ROLLBACK_REG_PENDING, ROLLBACK_PEND_NONE);
    }

    Pending = RollbackRtcRead(ROLLBACK_REG_PENDING);
    if (Pending == ROLLBACK_PEND_FACT) {
        RollbackCommitSnapshot(Runtime, gFactoryName);
        RollbackRtcWrite(ROLLBACK_REG_PENDING, ROLLBACK_PEND_NONE);
    } else if (Pending == ROLLBACK_PEND_GOLDEN) {
        RollbackCommitSnapshot(Runtime, gGoldenName);
        RollbackRtcWrite(ROLLBACK_REG_PENDING, ROLLBACK_PEND_NONE);
    } else if (Pending != ROLLBACK_PEND_NONE) {
        RollbackRtcWrite(ROLLBACK_REG_PENDING, ROLLBACK_PEND_NONE);
    }

    /* Record immutable clean patched defaults on the first clean boot. */
    if (!RollbackVarExists(Runtime, gFactoryName)) {
        RollbackSaveSnapshot(Runtime, gFactoryName);
    }

    /* Snapshot current working config BEFORE ProcessRequest applies an untested edit. */
    RollbackSaveSnapshot(Runtime, gGoldenName);
    RollbackRtcWrite(ROLLBACK_REG_DONE, 1);
}

EFI_STATUS EFIAPI BridgeEntry(IN EFI_HANDLE ImageHandle, IN EFI_SYSTEM_TABLE *SystemTable) {
    EFI_RUNTIME_SERVICES *Runtime = SystemTable->RuntimeServices;
    BSL_STATE_HEADER *Header = (BSL_STATE_HEADER *)gState;
    UINTN Position = sizeof(*Header);
    UINTN Index;
    UINT32 ResetFlags = 0;
    EFI_STATUS StateStatus;

    (void)ImageHandle;
    HandleRollbackDxe(Runtime);
    ProcessRequest(Runtime, &ResetFlags);
    ZeroBytes(gState, sizeof(gState));
    CopyBytes(Header->Magic, "BSLSTATE", 8);
    Header->Version = 1;

    for (Index = 0; Index < sizeof(gTargets) / sizeof(gTargets[0]); Index++) {
        BSL_STATE_ENTRY *Entry;
        UINTN NameBytes = StringBytes(gTargets[Index].Name);
        UINTN DataBytes = 0;
        UINT32 Attributes = 0;
        EFI_STATUS Status;

        if (Position + sizeof(*Entry) + NameBytes > sizeof(gState)) break;
        Entry = (BSL_STATE_ENTRY *)(gState + Position);
        Position += sizeof(*Entry);
        CopyBytes(&Entry->Guid, &gTargets[Index].Guid, sizeof(Entry->Guid));
        Entry->NameBytes = (UINT32)NameBytes;
        CopyBytes(gState + Position, gTargets[Index].Name, NameBytes);
        Position += NameBytes;

        Status = Runtime->GetVariable(gTargets[Index].Name, &gTargets[Index].Guid, &Attributes, &DataBytes, 0);
        if (Status == EFI_BUFFER_TOO_SMALL && DataBytes <= sizeof(gState) - Position) {
            Status = Runtime->GetVariable(gTargets[Index].Name, &gTargets[Index].Guid, &Attributes, &DataBytes, gState + Position);
            if (Status != EFI_SUCCESS || DataBytes > sizeof(gState) - Position) {
                DataBytes = 0;
            }
        } else {
            DataBytes = 0;
        }
        Entry->Attributes = Attributes;
        Entry->DataBytes = (UINT32)DataBytes;
        Entry->Status = Status;
        Position += DataBytes;
        Header->EntryCount++;
    }

    Header->TotalSize = (UINT32)Position;
    StateStatus = Runtime->SetVariable(
        gStateName,
        &gBridgeGuid,
        EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS,
        Position,
        gState
    );

    if (ResetFlags != 0) {
        EFI_RESET_TYPE ResetType = (ResetFlags & BSL_REQUEST_FLAG_AUTO_WARM_RESET) != 0
            ? EfiResetWarm
            : EfiResetCold;
        if (Runtime->ResetSystem != 0) {
            Runtime->ResetSystem(ResetType, EFI_SUCCESS, 0, 0);
        }
        /* Fallback when dispatched before ResetSystemRuntimeDxe: Intel PCH CF9 reset. */
        if (ResetType == EfiResetWarm) {
            BridgeOutB(0xCF9, 0x02);
            BridgeOutB(0xCF9, 0x06);
        } else {
            BridgeOutB(0xCF9, 0x06);
            BridgeOutB(0xCF9, 0x0E);
        }
        for (;;) {
            __asm__ volatile ("hlt");
        }
    }

    return StateStatus;
}
