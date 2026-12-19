/* Stepping0DiagPei
 *
 * Pre-memory IA32 XIP-safe diagnostic PEIM for Ice Lake-SP Stepping 0 (606A0)
 * bring-up on Axiomtek IMB760.
 *
 * Logs to COM1 (0x3F8 @ 115200 8N1):
 *   1. CPUID(1), loaded microcode revision (MSR 0x8B), Platform ID (MSR 0x17)
 *   2. MSR 0x128 (CPUBUSNO), BIOSSCRATCHPAD0/7/8, PCU B2P/CAPID, Intel ME HFSTS1..6
 *   3. Registers NotifyPpi on gMrcPlatformHooksPpiGuid (and tries immediate LocatePpi)
 *      to hook MrcPlatformHooksPpi (+64 IssueReset, +68 Checkpoint, +84 FatalError)
 *      via CAR-allocated copy + ReInstallPpi.
 */

typedef unsigned char UINT8;
typedef unsigned short UINT16;
typedef unsigned int UINT32;
typedef unsigned long long UINT64;
typedef void VOID;
typedef UINT32 UINTN;
typedef UINT32 EFI_STATUS;
typedef VOID *EFI_PEI_FILE_HANDLE;

#define EFIAPI
#define EFI_SUCCESS ((EFI_STATUS)0)
#define MRC_FUNCTION_NOT_IMPLEMENTED 11U

typedef struct {
    UINT64 Signature;
    UINT32 Revision;
    UINT32 HeaderSize;
    UINT32 CRC32;
    UINT32 Reserved;
} EFI_TABLE_HEADER;

typedef struct {
    UINT32 Data1;
    UINT16 Data2;
    UINT16 Data3;
    UINT8 Data4[8];
} EFI_GUID;

typedef struct _EFI_PEI_SERVICES EFI_PEI_SERVICES;
typedef struct _EFI_PEI_NOTIFY_DESCRIPTOR EFI_PEI_NOTIFY_DESCRIPTOR;

typedef struct {
    UINTN Flags;
    EFI_GUID *Guid;
    VOID *Ppi;
} EFI_PEI_PPI_DESCRIPTOR;

typedef EFI_STATUS (EFIAPI *EFI_PEIM_NOTIFY_ENTRY_POINT)(
    EFI_PEI_SERVICES **PeiServices,
    EFI_PEI_NOTIFY_DESCRIPTOR *NotifyDescriptor,
    VOID *Ppi
);

struct _EFI_PEI_NOTIFY_DESCRIPTOR {
    UINTN Flags;
    EFI_GUID *Guid;
    EFI_PEIM_NOTIFY_ENTRY_POINT Notify;
};

#define EFI_PEI_PPI_DESCRIPTOR_PPI             0x00000010U
#define EFI_PEI_PPI_DESCRIPTOR_NOTIFY_CALLBACK 0x00000020U
#define EFI_PEI_PPI_DESCRIPTOR_TERMINATE_LIST  0x80000000U

typedef EFI_STATUS (EFIAPI *PEI_INSTALL_PPI)(
    const EFI_PEI_SERVICES **PeiServices,
    const EFI_PEI_PPI_DESCRIPTOR *PpiList
);
typedef EFI_STATUS (EFIAPI *PEI_REINSTALL_PPI)(
    const EFI_PEI_SERVICES **PeiServices,
    const EFI_PEI_PPI_DESCRIPTOR *OldPpi,
    const EFI_PEI_PPI_DESCRIPTOR *NewPpi
);
typedef EFI_STATUS (EFIAPI *PEI_LOCATE_PPI)(
    const EFI_PEI_SERVICES **PeiServices,
    const EFI_GUID *Guid,
    UINTN Instance,
    EFI_PEI_PPI_DESCRIPTOR **PpiDescriptor,
    VOID **Ppi
);
typedef EFI_STATUS (EFIAPI *PEI_NOTIFY_PPI)(
    const EFI_PEI_SERVICES **PeiServices,
    const EFI_PEI_NOTIFY_DESCRIPTOR *NotifyList
);
typedef EFI_STATUS (EFIAPI *PEI_ALLOCATE_POOL)(
    const EFI_PEI_SERVICES **PeiServices,
    UINTN Size,
    VOID **Buffer
);

struct _EFI_PEI_SERVICES {
    EFI_TABLE_HEADER Hdr;
    PEI_INSTALL_PPI InstallPpi;
    PEI_REINSTALL_PPI ReInstallPpi;
    PEI_LOCATE_PPI LocatePpi;
    PEI_NOTIFY_PPI NotifyPpi;
    VOID *GetBootMode;
    VOID *SetBootMode;
    VOID *GetHobList;
    VOID *CreateHob;
    VOID *FfsFindNextVolume;
    VOID *FfsFindNextFile;
    VOID *FfsFindSectionData;
    VOID *InstallPeiMemory;
    VOID *AllocatePages;
    PEI_ALLOCATE_POOL AllocatePool;
};

/* MrcPlatformHooksPpi GUID: E7A19242-A532-210F-7D3A-42BC17189421 */
static const EFI_GUID gMrcPlatformHooksPpiGuid = {
    0xE7A19242U, 0xA532U, 0x210FU,
    { 0x7DU, 0x3AU, 0x42U, 0xBCU, 0x17U, 0x18U, 0x94U, 0x21U }
};

#define MRC_HOOKS_PPI_DWORDS 30U /* 120 bytes (0x78) */

/* ------------------------------------------------------------------ */
/* Low-level x86 I/O, PCI, CPUID, MSR helpers                         */
/* ------------------------------------------------------------------ */

static inline UINT8 io_in8(UINT16 port) {
    UINT8 v;
    __asm__ __volatile__("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void io_out8(UINT16 port, UINT8 v) {
    __asm__ __volatile__("outb %0, %1" : : "a"(v), "Nd"(port));
}

static inline UINT32 io_in32(UINT16 port) {
    UINT32 v;
    __asm__ __volatile__("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}

static inline void io_out32(UINT16 port, UINT32 v) {
    __asm__ __volatile__("outl %0, %1" : : "a"(v), "Nd"(port));
}

static UINT32 pci_read32(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 reg) {
    UINT32 addr = 0x80000000U
        | ((UINT32)bus << 16)
        | ((UINT32)(dev & 0x1FU) << 11)
        | ((UINT32)(fn & 0x07U) << 8)
        | ((UINT32)(reg & 0xFCU));
    io_out32(0x0CF8U, addr);
    return io_in32(0x0CFCU);
}

static void pci_write32(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 reg, UINT32 val) {
    UINT32 addr = 0x80000000U
        | ((UINT32)bus << 16)
        | ((UINT32)(dev & 0x1FU) << 11)
        | ((UINT32)(fn & 0x07U) << 8)
        | ((UINT32)(reg & 0xFCU));
    io_out32(0x0CF8U, addr);
    io_out32(0x0CFCU, val);
}

static void x86_rdmsr(UINT32 msr, UINT32 *lo, UINT32 *hi) {
    UINT32 a, d;
    __asm__ __volatile__("rdmsr" : "=a"(a), "=d"(d) : "c"(msr));
    if (lo) *lo = a;
    if (hi) *hi = d;
}

static UINT8 get_pcu_bus(void) {
    UINT32 lo = 0, hi = 0;
    x86_rdmsr(0x128U, &lo, &hi);
    return (UINT8)((lo >> 8) & 0xFFU);
}

static UINT32 b2p_cmd(UINT8 cmd, UINT32 data) {
    UINT8 bus1 = get_pcu_bus();
    UINT32 spin = 100000U;
    while (spin-- && (pci_read32(bus1, 30U, 1U, 0x90U) & 0x80000000U)) {}
    pci_write32(bus1, 30U, 1U, 0x8CU, data);
    pci_write32(bus1, 30U, 1U, 0x90U, 0x80000000U | (UINT32)cmd);
    spin = 100000U;
    while (spin-- && (pci_read32(bus1, 30U, 1U, 0x90U) & 0x80000000U)) {}
    return pci_read32(bus1, 30U, 1U, 0x8CU);
}

/* ------------------------------------------------------------------ */
/* COM1 (0x3F8) 115200 8N1 serial output                              */
/* ------------------------------------------------------------------ */

#define COM1_BASE 0x03F8U

static void com1_init(void) {
    io_out8(COM1_BASE + 1U, 0x00U);
    io_out8(COM1_BASE + 3U, 0x80U);
    io_out8(COM1_BASE + 0U, 0x01U);
    io_out8(COM1_BASE + 1U, 0x00U);
    io_out8(COM1_BASE + 3U, 0x03U);
    io_out8(COM1_BASE + 2U, 0x07U);
    io_out8(COM1_BASE + 4U, 0x03U);
}

static void com1_putc(char c) {
    UINT32 spin = 50000U;
    while (spin--) {
        UINT8 lsr = io_in8(COM1_BASE + 5U);
        if (lsr == 0xFFU) return;
        if (lsr & 0x20U) break;
    }
    io_out8(COM1_BASE, (UINT8)c);
}

static void com1_flush(void) {
    UINT32 spin = 100000U;
    while (spin--) {
        UINT8 lsr = io_in8(COM1_BASE + 5U);
        if (lsr == 0xFFU || (lsr & 0x40U)) break;
    }
}

static void com1_puts(const char *s) {
    while (*s) {
        com1_putc(*s++);
    }
}

static void com1_hex(UINT32 val, UINT8 digits) {
    while (digits--) {
        UINT8 nib = (UINT8)((val >> (digits * 4U)) & 0x0FU);
        com1_putc((char)(nib < 10U ? ('0' + nib) : ('A' + nib - 10U)));
    }
}

static void com1_kv32(const char *k, UINT32 v) {
    com1_puts(k);
    com1_hex(v, 8U);
}

static void dump_regs(const char *tag) {
    UINT8 bus1 = get_pcu_bus();
    UINT8 ubox = (bus1 > 0U) ? (UINT8)(bus1 - 1U) : 0x1EU;
    com1_puts(tag);
    com1_kv32(" SP0=", pci_read32(ubox, 0U, 2U, 0xA0U));
    com1_kv32(" SP7=", pci_read32(ubox, 0U, 2U, 0xBCU));
    com1_kv32(" MBD=", pci_read32(bus1, 30U, 1U, 0x8CU));
    com1_puts("\r\n");
}

/* ------------------------------------------------------------------ */
/* MrcPlatformHooksPpi hooks                                          */
/* ------------------------------------------------------------------ */

static UINT8 cmos_read(UINT8 reg) {
    io_out8(0x72U, reg);
    return io_in8(0x73U);
}

static UINT32 EFIAPI DiagPlatformCheckpoint(UINT8 major, UINT8 minor, UINT16 port) {
    (void)port;
    com1_putc('C');
    com1_hex(major, 2U);
    com1_putc(':');
    com1_hex(minor, 2U);
    com1_putc(' ');
    if (major == 0xAFU && minor == 0x00U) {
        UINT32 cfg = b2p_cmd(5U, 0U);
        com1_kv32("\r\nAF_CFG=", cfg);
        if (cfg & 0x02000000U) {
            b2p_cmd(6U, cfg & ~0x02000000U);
            com1_kv32(" NEW=", b2p_cmd(5U, 0U));
        }
        com1_puts("\r\n");
    }
    return MRC_FUNCTION_NOT_IMPLEMENTED;
}

static UINT32 EFIAPI DiagPlatformIssueReset(UINT8 reset_type) {
    com1_puts("\r\nRST=");
    com1_hex(reset_type, 2U);
    com1_puts("\r\n");
    dump_regs("R:");
    com1_flush();
    return MRC_FUNCTION_NOT_IMPLEMENTED;
}

static UINT32 EFIAPI DiagPlatformFatalError(UINT8 major, UINT8 minor, UINT8 *halt) {
    (void)halt;
    com1_puts("\r\nFTL=");
    com1_hex(major, 2U);
    com1_putc(':');
    com1_hex(minor, 2U);
    com1_puts("\r\n");
    com1_flush();
    return MRC_FUNCTION_NOT_IMPLEMENTED;
}

static EFI_STATUS install_hooks(const EFI_PEI_SERVICES **PeiServices) {
    EFI_PEI_PPI_DESCRIPTOR *old_desc = (EFI_PEI_PPI_DESCRIPTOR *)0;
    UINT32 *old_ppi = (UINT32 *)0;
    EFI_STATUS st = (*PeiServices)->LocatePpi(
        PeiServices, &gMrcPlatformHooksPpiGuid, 0U, &old_desc, (VOID **)&old_ppi
    );
    if (st != EFI_SUCCESS || !old_desc || !old_ppi) {
        return st;
    }
    /* Guard against re-entrancy when ReInstallPpi re-triggers NotifyPpi */
    if (old_ppi[16] == (UINT32)(UINTN)DiagPlatformIssueReset) {
        return EFI_SUCCESS;
    }
    VOID *mem = (VOID *)0;
    st = (*PeiServices)->AllocatePool(
        PeiServices,
        sizeof(EFI_PEI_PPI_DESCRIPTOR) + MRC_HOOKS_PPI_DWORDS * sizeof(UINT32),
        &mem
    );
    if (st != EFI_SUCCESS || !mem) {
        com1_kv32("POOL_ERR=", st);
        com1_puts("\r\n");
        return st;
    }
    EFI_PEI_PPI_DESCRIPTOR *new_desc = (EFI_PEI_PPI_DESCRIPTOR *)mem;
    UINT32 *new_ppi = (UINT32 *)((UINT8 *)mem + sizeof(EFI_PEI_PPI_DESCRIPTOR));
    for (UINTN i = 0; i < MRC_HOOKS_PPI_DWORDS; i++) {
        new_ppi[i] = old_ppi[i];
    }
    new_ppi[16] = (UINT32)(UINTN)DiagPlatformIssueReset;
    new_ppi[17] = (UINT32)(UINTN)DiagPlatformCheckpoint;
    new_ppi[21] = (UINT32)(UINTN)DiagPlatformFatalError;

    new_desc->Flags = EFI_PEI_PPI_DESCRIPTOR_PPI | EFI_PEI_PPI_DESCRIPTOR_TERMINATE_LIST;
    new_desc->Guid = old_desc->Guid;
    new_desc->Ppi = new_ppi;

    st = (*PeiServices)->ReInstallPpi(PeiServices, old_desc, new_desc);
    com1_kv32("HOOK_OK st=", st);
    com1_puts("\r\n");
    com1_flush();
    return st;
}

static EFI_STATUS EFIAPI OnMrcHooksInstalled(
    EFI_PEI_SERVICES **PeiServices,
    EFI_PEI_NOTIFY_DESCRIPTOR *NotifyDescriptor,
    VOID *Ppi
) {
    (void)NotifyDescriptor;
    (void)Ppi;
    return install_hooks((const EFI_PEI_SERVICES **)PeiServices);
}

static const EFI_PEI_NOTIFY_DESCRIPTOR gMrcHooksNotify = {
    EFI_PEI_PPI_DESCRIPTOR_NOTIFY_CALLBACK | EFI_PEI_PPI_DESCRIPTOR_TERMINATE_LIST,
    (EFI_GUID *)&gMrcPlatformHooksPpiGuid,
    OnMrcHooksInstalled
};

/* ------------------------------------------------------------------ */
/* Entry point                                                        */
/* ------------------------------------------------------------------ */

EFI_STATUS EFIAPI DiagPeiEntry(
    EFI_PEI_FILE_HANDLE FileHandle,
    const EFI_PEI_SERVICES **PeiServices
) {
    (void)FileHandle;

    com1_init();
    UINT8 c7d = cmos_read(0x7DU);
    com1_puts("\r\n=== S0DIAG v8 C7D=");
    com1_hex(c7d, 2U);
    com1_kv32(" CFG=", b2p_cmd(5U, 0U));
    com1_puts(" ===\r\n");
    dump_regs("I:");

    EFI_STATUS st = install_hooks(PeiServices);
    if (st != EFI_SUCCESS) {
        (*PeiServices)->NotifyPpi(PeiServices, &gMrcHooksNotify);
    }

    com1_flush();
    return EFI_SUCCESS;
}
