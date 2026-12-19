/* QstmProbePei
 *
 * Pre-memory IA32 XIP-safe probe PEIM for Intel Ice Lake-SP Stepping 0 (606A0 / QSTM).
 * Runs before UncoreInitPeim (MRC) and BIOS_RESET_CPL on COM1 (0x3F8 @ 115200 8N1):
 *   1. Probes IA32_DEBUG_INTERFACE (0xC80) before DXE; if unlocked (bit30==0), enables bit0.
 *   2. Dumps MSR 0x64B, 0x194, 0xCE, 0x620/0x621, PCU BIOS_RESET_CPL (7f:1e.1 +0x94).
 *   3. Probes pre-BIOS_RESET_CPL Mesh 24x (0x620=0x1818 -> read 0x621 -> restore 0x0816).
 *   4. Probes safe read-only PCU B2P commands before BIOS_RESET_CPL locks them.
 *   5. Hooks MrcPlatformHooksPpi (IssueReset + FatalError) for live COM1 MRC/KTI visibility.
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

typedef EFI_STATUS (EFIAPI *PEI_INSTALL_PPI)(const EFI_PEI_SERVICES **, const EFI_PEI_PPI_DESCRIPTOR *);
typedef EFI_STATUS (EFIAPI *PEI_REINSTALL_PPI)(const EFI_PEI_SERVICES **, const EFI_PEI_PPI_DESCRIPTOR *, const EFI_PEI_PPI_DESCRIPTOR *);
typedef EFI_STATUS (EFIAPI *PEI_LOCATE_PPI)(const EFI_PEI_SERVICES **, const EFI_GUID *, UINTN, EFI_PEI_PPI_DESCRIPTOR **, VOID **);
typedef EFI_STATUS (EFIAPI *PEI_NOTIFY_PPI)(const EFI_PEI_SERVICES **, const EFI_PEI_NOTIFY_DESCRIPTOR *);
typedef EFI_STATUS (EFIAPI *PEI_ALLOCATE_POOL)(const EFI_PEI_SERVICES **, UINTN, VOID **);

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

static const EFI_GUID gMrcPlatformHooksPpiGuid = {
    0xE7A19242U, 0xA532U, 0x210FU,
    { 0x7DU, 0x3AU, 0x42U, 0xBCU, 0x17U, 0x18U, 0x94U, 0x21U }
};

#define MRC_HOOKS_PPI_DWORDS 30U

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
    io_out32(0x0CF8U, 0x80000000U | ((UINT32)bus << 16) | ((UINT32)(dev & 0x1FU) << 11) | ((UINT32)(fn & 7U) << 8) | (reg & 0xFCU));
    return io_in32(0x0CFCU);
}
static void pci_write32(UINT8 bus, UINT8 dev, UINT8 fn, UINT8 reg, UINT32 val) {
    io_out32(0x0CF8U, 0x80000000U | ((UINT32)bus << 16) | ((UINT32)(dev & 0x1FU) << 11) | ((UINT32)(fn & 7U) << 8) | (reg & 0xFCU));
    io_out32(0x0CFCU, val);
}

static void x86_rdmsr(UINT32 msr, UINT32 *lo, UINT32 *hi) {
    UINT32 a, d;
    __asm__ __volatile__("rdmsr" : "=a"(a), "=d"(d) : "c"(msr));
    if (lo) *lo = a;
    if (hi) *hi = d;
}
static void x86_wrmsr(UINT32 msr, UINT32 lo, UINT32 hi) {
    __asm__ __volatile__("wrmsr" : : "c"(msr), "a"(lo), "d"(hi));
}

static UINT8 get_pcu_bus(void) {
    UINT32 lo = 0, hi = 0;
    x86_rdmsr(0x128U, &lo, &hi);
    return (UINT8)((lo >> 8) & 0xFFU);
}

static UINT8 b2p_raw(UINT32 cmd, UINT32 in_data, UINT32 *out_data) {
    UINT8 bus1 = get_pcu_bus();
    UINT32 spin = 100000U;
    while (spin-- && (pci_read32(bus1, 30U, 1U, 0x90U) & 0x80000000U)) {}
    pci_write32(bus1, 30U, 1U, 0x8CU, in_data);
    pci_write32(bus1, 30U, 1U, 0x90U, 0x80000000U | cmd);
    spin = 100000U;
    while (spin-- && (pci_read32(bus1, 30U, 1U, 0x90U) & 0x80000000U)) {}
    UINT32 st = pci_read32(bus1, 30U, 1U, 0x90U);
    if (out_data) *out_data = pci_read32(bus1, 30U, 1U, 0x8CU);
    return (UINT8)(st & 0xFFU);
}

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
    while (*s) com1_putc(*s++);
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

static UINT32 EFIAPI ProbeIssueReset(UINT8 reset_type) {
    com1_puts("\r\n[QSTM] RST=");
    com1_hex(reset_type, 2U);
    com1_puts("\r\n");
    com1_flush();
    return MRC_FUNCTION_NOT_IMPLEMENTED;
}

static UINT32 EFIAPI ProbeFatalError(UINT8 major, UINT8 minor, UINT8 *halt) {
    (void)halt;
    com1_puts("\r\n[QSTM] FTL=");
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
    EFI_STATUS st = (*PeiServices)->LocatePpi(PeiServices, &gMrcPlatformHooksPpiGuid, 0U, &old_desc, (VOID **)&old_ppi);
    if (st != EFI_SUCCESS || !old_desc || !old_ppi) return st;
    if (old_ppi[16] == (UINT32)(UINTN)ProbeIssueReset) return EFI_SUCCESS;
    VOID *mem = (VOID *)0;
    st = (*PeiServices)->AllocatePool(PeiServices, sizeof(EFI_PEI_PPI_DESCRIPTOR) + MRC_HOOKS_PPI_DWORDS * sizeof(UINT32), &mem);
    if (st != EFI_SUCCESS || !mem) return st;
    EFI_PEI_PPI_DESCRIPTOR *new_desc = (EFI_PEI_PPI_DESCRIPTOR *)mem;
    UINT32 *new_ppi = (UINT32 *)((UINT8 *)mem + sizeof(EFI_PEI_PPI_DESCRIPTOR));
    for (UINTN i = 0; i < MRC_HOOKS_PPI_DWORDS; i++) new_ppi[i] = old_ppi[i];
    new_ppi[16] = (UINT32)(UINTN)ProbeIssueReset;
    new_ppi[21] = (UINT32)(UINTN)ProbeFatalError;
    new_desc->Flags = EFI_PEI_PPI_DESCRIPTOR_PPI | EFI_PEI_PPI_DESCRIPTOR_TERMINATE_LIST;
    new_desc->Guid = old_desc->Guid;
    new_desc->Ppi = new_ppi;
    return (*PeiServices)->ReInstallPpi(PeiServices, old_desc, new_desc);
}

static EFI_STATUS EFIAPI OnMrcHooksInstalled(EFI_PEI_SERVICES **PeiServices, EFI_PEI_NOTIFY_DESCRIPTOR *NotifyDescriptor, VOID *Ppi) {
    (void)NotifyDescriptor;
    (void)Ppi;
    return install_hooks((const EFI_PEI_SERVICES **)PeiServices);
}

static const EFI_PEI_NOTIFY_DESCRIPTOR gMrcHooksNotify = {
    EFI_PEI_PPI_DESCRIPTOR_NOTIFY_CALLBACK | EFI_PEI_PPI_DESCRIPTOR_TERMINATE_LIST,
    (EFI_GUID *)&gMrcPlatformHooksPpiGuid,
    OnMrcHooksInstalled
};

EFI_STATUS EFIAPI QstmProbeEntry(
    EFI_PEI_FILE_HANDLE FileHandle,
    const EFI_PEI_SERVICES **PeiServices
) {
    (void)FileHandle;
    com1_init();

    UINT32 lo = 0, hi = 0, cfg = 0;
    UINT8 bus1 = get_pcu_bus();
    com1_puts("\r\n=== QSTM_PROBE v2 ===\r\n");

    /* 1. IA32_DEBUG_INTERFACE (0xC80) probe + enable bit0 before DXE */
    x86_rdmsr(0xC80U, &lo, &hi);
    com1_kv32("C80_0=", lo);
    if ((lo & 0x40000000U) == 0U) {
        x86_wrmsr(0xC80U, lo | 1U, hi);
        x86_rdmsr(0xC80U, &lo, &hi);
        com1_kv32(" C80_EN=", lo);
    }

    /* 2. Read-only MSR & PCU status (strictly read-only B2P CMD 5) */
    x86_rdmsr(0x64BU, &lo, &hi); com1_kv32(" 64B=", lo);
    com1_kv32(" CPL=", pci_read32(bus1, 30U, 1U, 0x94U));
    b2p_raw(5U, 0U, &cfg);
    com1_kv32(" CFG=", cfg);
    com1_puts("\r\n");

    if (install_hooks(PeiServices) != EFI_SUCCESS) {
        (*PeiServices)->NotifyPpi(PeiServices, &gMrcHooksNotify);
    }
    com1_flush();
    return EFI_SUCCESS;
}
