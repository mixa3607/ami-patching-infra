/* BiosStateRollbackPei
 *
 * Pre-memory PEI recovery & remote reset module (IA32 XIP-safe).
 *
 * Injected over OememPei (last PEIM in FV 61C0F511) with depex:
 *   PUSH gEfiPeiReadOnlyVariable2PpiGuid END
 * Because FV order is UncoreInitPeim (0x1C2C550) < NvramPei (0x1D93188) <
 * PeiIpmiInitialize (0x1D9F668) < OememPei (0x1DD91B0), this PEIM always
 * dispatches right after NvramPei and PeiIpmiInitialize, and BEFORE
 * UncoreInitPeim (MRC) runs on the next pass.
 *
 * Triggers:
 *   1. IPMI Chassis Boot Flags `clear-cmos` (NetFn 0x00, Cmd 0x09, Param 5):
 *      clears the IPMI boot flag and replaces ReadOnlyVariable2 PPI in-place
 *      (ReInstallPpi) to serve `BslFactoryDefaults` (fallback `BslRollbackGolden`).
 *   2. 3 consecutive pre-DXE hangs (RTC CMOS 0x38..0x3B counter >= 3):
 *      replaces ReadOnlyVariable2 PPI in-place to serve `BslRollbackGolden`
 *      (fallback `BslFactoryDefaults`).
 *
 * All mutable runtime state is stored in CAR RAM via AllocatePool so the
 * PEIM is 100% safe executing in place (XIP) from read-only SPI flash.
 */

#include "rollback.h"

#define GOLDEN_MAX_CAPACITY (32U * 1024U)

/* ------------------------------------------------------------------ */
/* PI 1.2+ PEI types (IA32, UINTN = UINT32, EFIAPI = cdecl)           */
/* ------------------------------------------------------------------ */

typedef struct _EFI_PEI_SERVICES EFI_PEI_SERVICES;
typedef VOID *EFI_PEI_FILE_HANDLE;
typedef VOID *EFI_PEI_FV_HANDLE;

typedef struct _EFI_PEI_PPI_DESCRIPTOR {
    UINTN Flags;
    EFI_GUID *Guid;
    VOID *Ppi;
} EFI_PEI_PPI_DESCRIPTOR;

#define EFI_PEI_PPI_DESCRIPTOR_PPI            0x00000010U
#define EFI_PEI_PPI_DESCRIPTOR_TERMINATE_LIST 0x80000000U

typedef EFI_STATUS (EFIAPI *PEI_INSTALL_PPI)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN CONST EFI_PEI_PPI_DESCRIPTOR *PpiList
);
typedef EFI_STATUS (EFIAPI *PEI_REINSTALL_PPI)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN CONST EFI_PEI_PPI_DESCRIPTOR *OldPpi,
    IN CONST EFI_PEI_PPI_DESCRIPTOR *NewPpi
);
typedef EFI_STATUS (EFIAPI *PEI_LOCATE_PPI)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN CONST EFI_GUID *Guid,
    IN UINTN Instance,
    OUT EFI_PEI_PPI_DESCRIPTOR **PpiDescriptor,
    IN OUT VOID **Ppi
);
typedef EFI_STATUS (EFIAPI *PEI_NOTIFY_PPI)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN CONST EFI_PEI_PPI_DESCRIPTOR *NotifyList
);
typedef EFI_STATUS (EFIAPI *PEI_GET_BOOT_MODE)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    OUT UINT32 *BootMode
);
typedef EFI_STATUS (EFIAPI *PEI_SET_BOOT_MODE)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN UINT32 BootMode
);
typedef EFI_STATUS (EFIAPI *PEI_GET_HOB_LIST)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    OUT VOID **HobList
);
typedef EFI_STATUS (EFIAPI *PEI_CREATE_HOB)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN UINT16 Type,
    IN UINT16 Length,
    OUT VOID **Hob
);
typedef EFI_STATUS (EFIAPI *PEI_FFS_FIND_NEXT_VOLUME)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN UINTN Instance,
    OUT EFI_PEI_FV_HANDLE *VolumeHandle
);
typedef EFI_STATUS (EFIAPI *PEI_FFS_FIND_NEXT_FILE)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN UINT8 SearchType,
    IN EFI_PEI_FV_HANDLE VolumeHandle,
    OUT EFI_PEI_FILE_HANDLE *FileHandle
);
typedef EFI_STATUS (EFIAPI *PEI_FFS_FIND_SECTION_DATA)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN UINT8 SectionType,
    IN EFI_PEI_FILE_HANDLE FileHandle,
    OUT VOID **SectionData
);
typedef EFI_STATUS (EFIAPI *PEI_INSTALL_PEI_MEMORY)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN EFI_PHYSICAL_ADDRESS MemoryBegin,
    IN UINT64 MemoryLength
);
typedef EFI_STATUS (EFIAPI *PEI_ALLOCATE_PAGES)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN EFI_MEMORY_TYPE MemoryType,
    IN UINTN Pages,
    OUT EFI_PHYSICAL_ADDRESS *Memory
);
typedef EFI_STATUS (EFIAPI *PEI_ALLOCATE_POOL)(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN UINTN Size,
    OUT VOID **Buffer
);

struct _EFI_PEI_SERVICES {
    EFI_TABLE_HEADER Hdr;
    PEI_INSTALL_PPI InstallPpi;
    PEI_REINSTALL_PPI ReInstallPpi;
    PEI_LOCATE_PPI LocatePpi;
    PEI_NOTIFY_PPI NotifyPpi;
    PEI_GET_BOOT_MODE GetBootMode;
    PEI_SET_BOOT_MODE SetBootMode;
    PEI_GET_HOB_LIST GetHobList;
    PEI_CREATE_HOB CreateHob;
    PEI_FFS_FIND_NEXT_VOLUME FfsFindNextVolume;
    PEI_FFS_FIND_NEXT_FILE FfsFindNextFile;
    PEI_FFS_FIND_SECTION_DATA FfsFindSectionData;
    PEI_INSTALL_PEI_MEMORY InstallPeiMemory;
    PEI_ALLOCATE_PAGES AllocatePages;
    PEI_ALLOCATE_POOL AllocatePool;
};

/* EFI_PEI_READ_ONLY_VARIABLE2_PPI (PI 1.2+, GUID 2AB86EF5-ECB5-4134-B556-3854CA1FE1B4) */
typedef struct _EFI_PEI_READ_ONLY_VARIABLE2_PPI EFI_PEI_READ_ONLY_VARIABLE2_PPI;

typedef EFI_STATUS (EFIAPI *EFI_PEI_GET_VARIABLE2)(
    IN CONST EFI_PEI_READ_ONLY_VARIABLE2_PPI *This,
    IN CONST CHAR16 *VariableName,
    IN CONST EFI_GUID *VariableGuid,
    OUT UINT32 *Attributes,
    IN OUT UINTN *DataSize,
    OUT VOID *Data
);
typedef EFI_STATUS (EFIAPI *EFI_PEI_GET_NEXT_VARIABLE_NAME2)(
    IN CONST EFI_PEI_READ_ONLY_VARIABLE2_PPI *This,
    IN OUT UINTN *VariableNameSize,
    IN OUT CHAR16 *VariableName,
    IN OUT EFI_GUID *VariableGuid
);

struct _EFI_PEI_READ_ONLY_VARIABLE2_PPI {
    EFI_PEI_GET_VARIABLE2 GetVariable;
    EFI_PEI_GET_NEXT_VARIABLE_NAME2 GetNextVariableName;
};

/* AMI_PEI_IPMI_TRANSPORT_PPI (verified in PeiIpmiInitialize.efi) */
typedef struct _AMI_PEI_IPMI_TRANSPORT_PPI AMI_PEI_IPMI_TRANSPORT_PPI;

typedef EFI_STATUS (EFIAPI *AMI_PEI_SEND_IPMI_COMMAND)(
    IN AMI_PEI_IPMI_TRANSPORT_PPI *This,
    IN UINT8 NetFunction,
    IN UINT8 Lun,
    IN UINT8 Command,
    IN UINT8 *CommandData,
    IN UINT8 CommandDataSize,
    OUT UINT8 *ResponseData,
    IN OUT UINT8 *ResponseDataSize
);

struct _AMI_PEI_IPMI_TRANSPORT_PPI {
    UINT64 Revision;
    AMI_PEI_SEND_IPMI_COMMAND SendIpmiCommand;
};

#define EFI_HOB_TYPE_GUID_EXTENSION  0x0004U
#define EFI_HOB_TYPE_END_OF_HOB_LIST 0xFFFFU

typedef struct {
    UINT16 HobType;
    UINT16 HobLength;
    UINT32 Reserved;
} EFI_HOB_GENERIC_HEADER;

#pragma pack(push, 1)
typedef struct {
    UINT16 Limit;
    UINT32 Base;
} IA32_IDTR;
#pragma pack(pop)

/* GUID HOB storing the rollback snapshot and original NvramPei->GetVariable.
   Living in a standard PEI HOB means PeiCore migrates it cleanly from CAR to
   permanent DRAM, and patching RealVarPpi->GetVariable in place (without
   ReInstallPpi) preserves NvramPei's private PPI struct when NvramPei shadows
   itself into DRAM after MemoryDiscovered! */
typedef struct {
    EFI_HOB_GENERIC_HEADER Header;
    EFI_GUID Name;
    EFI_PEI_GET_VARIABLE2 OrigGetVariable;
    UINTN SnapshotSize;
    UINT8 SnapshotData[1];
} ROLLBACK_SHADOW_HOB;

/* ------------------------------------------------------------------ */
/* Read-only constants (safe in flash XIP)                            */
/* ------------------------------------------------------------------ */

static CONST CHAR16 gGoldenName[] = L"BslRollbackGolden";
static CONST CHAR16 gFactoryName[] = L"BslFactoryDefaults";
static CONST EFI_GUID gGoldenGuid = GOLDEN_VENDOR_GUID;
static CONST EFI_GUID gReadOnlyVar2PpiGuid = EFI_GUID_INIT(
    0x2AB86EF5, 0xECB5, 0x4134, 0xB5, 0x56, 0x38, 0x54, 0xCA, 0x1F, 0xE1, 0xB4
);
static CONST EFI_GUID gAmiPeiIpmiTransportPpiGuid = EFI_GUID_INIT(
    0x8122CEBD, 0xF4FD, 0x4EA8, 0x97, 0x6C, 0xF0, 0x03, 0xAD, 0xDC, 0x4C, 0xB4
);

static inline VOID OutB(UINT16 Port, UINT8 Value) {
    __asm__ volatile ("outb %0, %1" : : "a"(Value), "Nd"(Port) : "memory");
}

static inline UINT8 InB(UINT16 Port) {
    UINT8 Value;
    __asm__ volatile ("inb %1, %0" : "=a"(Value) : "Nd"(Port) : "memory");
    return Value;
}

/* Preserve original OememPei Super I/O (0x2E/0x2F LDN 7) board GPIO init. */
static VOID RunOriginalOememSioInit(VOID) {
    OutB(0x2E, 0x87);
    OutB(0x2E, 0x87);
    OutB(0x2E, 0x1A);
    OutB(0x2F, (UINT8)(InB(0x2F) & 0xCF));
    OutB(0x2E, 0x07);
    OutB(0x2F, 0x07);
    OutB(0x2E, 0xEC);
    OutB(0x2F, (UINT8)((InB(0x2F) & 0xCB) | 0x04));
    OutB(0x2E, 0xED);
    OutB(0x2F, (UINT8)(InB(0x2F) | 0x30));
    OutB(0x2E, 0xF0);
    (void)InB(0x2F);
    OutB(0x2F, 0x0F);
    OutB(0x2E, 0xF1);
    OutB(0x2F, (UINT8)(InB(0x2F) & 0x0F));
    OutB(0x2E, 0xAA);
}

#if defined(DEBUG_POST)
static inline VOID PostCode(UINT8 Code) {
    OutB(0x80, Code);
}
#else
#define PostCode(Code) ((VOID)0)
#endif

/* ------------------------------------------------------------------ */
/* Shadow EFI_PEI_READ_ONLY_VARIABLE2_PPI                             */
/* ------------------------------------------------------------------ */

static CONST EFI_PEI_SERVICES **GetPeiServices(VOID) {
    IA32_IDTR Idtr;
    __asm__ volatile ("sidt %0" : "=m"(Idtr));
    return *(CONST EFI_PEI_SERVICES ***)(UINTN)(Idtr.Base - 4U);
}

static ROLLBACK_SHADOW_HOB *FindShadowHob(VOID) {
    CONST EFI_PEI_SERVICES **PeiServices = GetPeiServices();
    VOID *HobList = 0;
    EFI_HOB_GENERIC_HEADER *H;

    if (PeiServices == 0 || *PeiServices == 0) return 0;
    if ((*PeiServices)->GetHobList(PeiServices, &HobList) != EFI_SUCCESS || HobList == 0) {
        return 0;
    }
    H = (EFI_HOB_GENERIC_HEADER *)HobList;
    while (H->HobType != EFI_HOB_TYPE_END_OF_HOB_LIST && H->HobLength >= sizeof(EFI_HOB_GENERIC_HEADER)) {
        if (H->HobType == EFI_HOB_TYPE_GUID_EXTENSION &&
            H->HobLength >= sizeof(ROLLBACK_SHADOW_HOB) &&
            EqualBytes(&((ROLLBACK_SHADOW_HOB *)H)->Name, &gGoldenGuid, sizeof(EFI_GUID))) {
            return (ROLLBACK_SHADOW_HOB *)H;
        }
        H = (EFI_HOB_GENERIC_HEADER *)((UINT8 *)H + H->HobLength);
    }
    return 0;
}

static EFI_STATUS EFIAPI ShadowGetVariable(
    IN CONST EFI_PEI_READ_ONLY_VARIABLE2_PPI *This,
    IN CONST CHAR16 *VariableName,
    IN CONST EFI_GUID *VariableGuid,
    OUT UINT32 *Attributes,
    IN OUT UINTN *DataSize,
    OUT VOID *Data
) {
    ROLLBACK_SHADOW_HOB *Hob;
    UINTN NameBytes;
    UINT32 SnapshotAttributes = 0;
    UINTN SnapshotBytes = 0;
    CONST VOID *Snapshot;

    if (This == 0 || VariableName == 0 || VariableGuid == 0 || DataSize == 0) {
        return EFI_INVALID_PARAMETER;
    }

    Hob = FindShadowHob();
    if (Hob == 0) {
        return EFI_NOT_FOUND;
    }

    NameBytes = StringBytes(VariableName);
    Snapshot = FindSnapshotEntry(
        Hob->SnapshotData,
        Hob->SnapshotSize,
        VariableGuid,
        (CONST UINT8 *)VariableName,
        NameBytes,
        &SnapshotAttributes,
        &SnapshotBytes
    );
    if (Snapshot != 0) {
        if (Attributes != 0) *Attributes = SnapshotAttributes;
        if (*DataSize < SnapshotBytes) {
            *DataSize = SnapshotBytes;
            return EFI_BUFFER_TOO_SMALL;
        }
        *DataSize = SnapshotBytes;
        if (Data != 0) CopyBytes(Data, Snapshot, SnapshotBytes);
        return EFI_SUCCESS;
    }

    if (Hob->OrigGetVariable != 0) {
        return Hob->OrigGetVariable(
            This, VariableName, VariableGuid, Attributes, DataSize, Data
        );
    }
    return EFI_NOT_FOUND;
}

/* ------------------------------------------------------------------ */
/* Helpers: IPMI clear-cmos check & shadow PPI installation           */
/* ------------------------------------------------------------------ */

static UINT8 CheckAndConsumeIpmiClearCmos(IN CONST EFI_PEI_SERVICES **PeiServices) {
    AMI_PEI_IPMI_TRANSPORT_PPI *IpmiPpi = 0;
    UINT8 GetCmd[3] = { 0x05, 0x00, 0x00 }; /* Param 5 = Boot Flags */
    UINT8 Resp[16];
    UINT8 RespSize = sizeof(Resp);
    EFI_STATUS Status;

    Status = (*PeiServices)->LocatePpi(
        PeiServices, &gAmiPeiIpmiTransportPpiGuid, 0, 0, (VOID **)&IpmiPpi
    );
    if (Status != EFI_SUCCESS || IpmiPpi == 0 || IpmiPpi->SendIpmiCommand == 0) {
        return 0;
    }

    ZeroBytes(Resp, sizeof(Resp));
    Status = IpmiPpi->SendIpmiCommand(
        IpmiPpi, 0x00, 0x00, 0x09, GetCmd, sizeof(GetCmd), Resp, &RespSize
    );
    if (Status != EFI_SUCCESS || RespSize < 5 || Resp[0] != 0x00) {
        return 0;
    }

    /* Resp[3] = Data1 (bit 7 = Boot Flags Valid), Resp[4] = Data2 (bit 7 = CMOS Clear) */
    if ((Resp[3] & 0x80) == 0 || (Resp[4] & 0x80) == 0) {
        return 0;
    }

    /* Clear Boot Flags Valid bit in BMC so subsequent boots run normally. */
    {
        UINT8 ClearCmd[6] = { 0x05, 0x00, 0x00, 0x00, 0x00, 0x00 };
        UINT8 ClearResp[8];
        UINT8 ClearRespSize = sizeof(ClearResp);
        IpmiPpi->SendIpmiCommand(
            IpmiPpi, 0x00, 0x00, 0x08, ClearCmd, sizeof(ClearCmd), ClearResp, &ClearRespSize
        );
    }
    return 1;
}

static UINT8 InstallShadowFromVariable(
    IN CONST EFI_PEI_SERVICES **PeiServices,
    IN EFI_PEI_READ_ONLY_VARIABLE2_PPI *RealVarPpi,
    IN CONST CHAR16 *VarName
) {
    UINTN DataSize = 0;
    UINT32 Attributes = 0;
    UINTN HobLen;
    EFI_STATUS Status;
    ROLLBACK_SHADOW_HOB *Hob = 0;

    if (RealVarPpi->GetVariable == ShadowGetVariable) {
        return 1;
    }

    Status = RealVarPpi->GetVariable(RealVarPpi, VarName, &gGoldenGuid, &Attributes, &DataSize, 0);
    if (Status != EFI_BUFFER_TOO_SMALL || DataSize < sizeof(ROLLBACK_HEADER) || DataSize > GOLDEN_MAX_CAPACITY) {
        return 0;
    }

    HobLen = (sizeof(ROLLBACK_SHADOW_HOB) + DataSize + 7U) & ~7U;
    if (HobLen > 0xFFF8U) {
        return 0;
    }

    Status = (*PeiServices)->CreateHob(
        PeiServices, EFI_HOB_TYPE_GUID_EXTENSION, (UINT16)HobLen, (VOID **)&Hob
    );
    if (Status != EFI_SUCCESS || Hob == 0) {
        return 0;
    }

    Status = RealVarPpi->GetVariable(
        RealVarPpi, VarName, &gGoldenGuid, &Attributes, &DataSize, Hob->SnapshotData
    );
    if (Status != EFI_SUCCESS) {
        return 0;
    }
    if (((CONST ROLLBACK_HEADER *)Hob->SnapshotData)->Magic != ROLLBACK_MAGIC) {
        return 0;
    }

    CopyBytes(&Hob->Name, &gGoldenGuid, sizeof(EFI_GUID));
    Hob->OrigGetVariable = RealVarPpi->GetVariable;
    Hob->SnapshotSize = DataSize;
    RealVarPpi->GetVariable = ShadowGetVariable;
    return 1;
}

/* ------------------------------------------------------------------ */
/* Entry point                                                        */
/* ------------------------------------------------------------------ */

EFI_STATUS EFIAPI RollbackPeiEntry(
    IN EFI_PEI_FILE_HANDLE FileHandle,
    IN CONST EFI_PEI_SERVICES **PeiServices
) {
    EFI_PEI_READ_ONLY_VARIABLE2_PPI *RealVarPpi = 0;
    UINT8 Counter;
    UINT8 Done;
    EFI_STATUS Status;

    (void)FileHandle;
    PostCode(0xE0);
    RunOriginalOememSioInit();

    Status = (*PeiServices)->LocatePpi(
        PeiServices, &gReadOnlyVar2PpiGuid, 0, 0, (VOID **)&RealVarPpi
    );
    if (Status != EFI_SUCCESS || RealVarPpi == 0) {
        return EFI_SUCCESS;
    }

    if (RtcRead(RTC_REG_MAGIC) != RTC_MAGIC_VALUE) {
        RtcWrite(RTC_REG_MAGIC, RTC_MAGIC_VALUE);
        RtcWrite(RTC_REG_COUNTER, 0);
        RtcWrite(RTC_REG_DONE, 0);
        RtcWrite(RTC_REG_PENDING, RTC_PENDING_NONE);
    }

    /* 1. Explicit remote IPMI `clear-cmos` overrides counter and restores factory defaults. */
    if (CheckAndConsumeIpmiClearCmos(PeiServices)) {
        if (InstallShadowFromVariable(PeiServices, RealVarPpi, gFactoryName)) {
            RtcWrite(RTC_REG_PENDING, RTC_PENDING_FACTORY);
            PostCode(0xE1);
        } else if (InstallShadowFromVariable(PeiServices, RealVarPpi, gGoldenName)) {
            RtcWrite(RTC_REG_PENDING, RTC_PENDING_GOLDEN);
            PostCode(0xE1);
        }
        RtcWrite(RTC_REG_COUNTER, 0);
        RtcWrite(RTC_REG_DONE, 0);
        return EFI_SUCCESS;
    }

    /* 1b. If a rollback/reset is already pending (e.g., MRC triggered an internal cold reset
       before DXE could commit), keep shadowing the same snapshot until DXE commits and clears it. */
    {
        UINT8 Pending = RtcRead(RTC_REG_PENDING);
        if (Pending == RTC_PENDING_FACTORY || Pending == RTC_PENDING_GOLDEN) {
            CONST CHAR16 *Name = (Pending == RTC_PENDING_FACTORY) ? gFactoryName : gGoldenName;
            if (InstallShadowFromVariable(PeiServices, RealVarPpi, Name)) {
                PostCode(Pending == RTC_PENDING_FACTORY ? 0xE1 : 0xE2);
            }
            return EFI_SUCCESS;
        }
    }

    /* 2. Consecutive pre-DXE hang counter -> auto-rollback to last known-good snapshot. */
    Done = RtcRead(RTC_REG_DONE);
    Counter = RtcRead(RTC_REG_COUNTER);

    if (Done == 1) {
        Counter = 0;
    } else if (Counter < 0xFF) {
        Counter++;
    }

    if (Counter >= ROLLBACK_MAX_FAILS) {
        if (InstallShadowFromVariable(PeiServices, RealVarPpi, gGoldenName)) {
            RtcWrite(RTC_REG_PENDING, RTC_PENDING_GOLDEN);
            PostCode(0xE2);
        } else if (InstallShadowFromVariable(PeiServices, RealVarPpi, gFactoryName)) {
            RtcWrite(RTC_REG_PENDING, RTC_PENDING_FACTORY);
            PostCode(0xE2);
        }
        Counter = 0;
    }

    RtcWrite(RTC_REG_COUNTER, Counter);
    RtcWrite(RTC_REG_DONE, 0);
    return EFI_SUCCESS;
}
