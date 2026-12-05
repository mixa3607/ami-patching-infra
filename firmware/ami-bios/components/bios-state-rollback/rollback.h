#ifndef BIOS_STATE_ROLLBACK_H
#define BIOS_STATE_ROLLBACK_H

/* ------------------------------------------------------------------ */
/* Base types (freestanding, no EDK2 headers)                         */
/* ------------------------------------------------------------------ */

typedef unsigned char UINT8;
typedef unsigned short UINT16;
typedef unsigned int UINT32;
typedef unsigned long long UINT64;
typedef signed long long INT64;
typedef void VOID;
typedef UINT16 CHAR16;
typedef VOID *EFI_HANDLE;
typedef VOID *EFI_EVENT;
typedef UINT64 EFI_PHYSICAL_ADDRESS;
typedef UINT32 EFI_MEMORY_TYPE;

#if defined(IA32)
typedef UINT32 UINTN;
typedef UINT32 EFI_STATUS;
#define EFIAPI
#define EFI_ERROR_BIT 0x80000000U
#else
typedef UINT64 UINTN;
typedef UINT64 EFI_STATUS;
#define EFIAPI __attribute__((ms_abi))
#define EFI_ERROR_BIT 0x8000000000000000ULL
#endif

#define IN
#define OUT
#define CONST const

#define EFI_SUCCESS           ((EFI_STATUS)0)
#define EFI_LOAD_ERROR        ((EFI_STATUS)(EFI_ERROR_BIT | 1))
#define EFI_INVALID_PARAMETER ((EFI_STATUS)(EFI_ERROR_BIT | 2))
#define EFI_UNSUPPORTED       ((EFI_STATUS)(EFI_ERROR_BIT | 3))
#define EFI_BAD_BUFFER_SIZE   ((EFI_STATUS)(EFI_ERROR_BIT | 4))
#define EFI_BUFFER_TOO_SMALL  ((EFI_STATUS)(EFI_ERROR_BIT | 5))
#define EFI_NOT_READY         ((EFI_STATUS)(EFI_ERROR_BIT | 6))
#define EFI_DEVICE_ERROR      ((EFI_STATUS)(EFI_ERROR_BIT | 7))
#define EFI_OUT_OF_RESOURCES  ((EFI_STATUS)(EFI_ERROR_BIT | 9))
#define EFI_NOT_FOUND         ((EFI_STATUS)(EFI_ERROR_BIT | 14))
#define EFI_ACCESS_DENIED     ((EFI_STATUS)(EFI_ERROR_BIT | 15))

#define EFI_VARIABLE_NON_VOLATILE       0x00000001U
#define EFI_VARIABLE_BOOTSERVICE_ACCESS 0x00000002U
#define EFI_VARIABLE_RUNTIME_ACCESS     0x00000004U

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

#define EFI_GUID_INIT(a, b, c, d1, d2, d3, d4, d5, d6, d7, d8) \
    { (a), (b), (c), { (d1), (d2), (d3), (d4), (d5), (d6), (d7), (d8) } }

/* ------------------------------------------------------------------ */
/* Rollback policy & RTC CMOS state                                   */
/* ------------------------------------------------------------------ */

/* RTC CMOS upper bank (0x72/0x73). Bytes 0x78..0x7B are verified
   writable and untouched across reboots by AMI BIOS on IMB760 (unlike
   lower/upper 0x38..0x3F which Intel C620 locks via RTC_CONF.LL/UL). */
#define RTC_INDEX_PORT  0x72
#define RTC_DATA_PORT   0x73
#define RTC_REG_MAGIC   0x78
#define RTC_REG_COUNTER 0x79
#define RTC_REG_DONE    0x7A
#define RTC_REG_PENDING 0x7B
#define RTC_MAGIC_VALUE 0xA5

#define RTC_PENDING_NONE    0
#define RTC_PENDING_GOLDEN  1
#define RTC_PENDING_FACTORY 2

/* Roll back to last known-good after this many consecutive pre-DXE hangs. */
#define ROLLBACK_MAX_FAILS 3

/* Vendor GUID + variable names for snapshots. */
#define GOLDEN_VENDOR_GUID \
    { 0x2ad85717, 0x6422, 0x46e7, { 0x9d, 0x3f, 0xa4, 0xe2, 0xf8, 0xd2, 0x78, 0xd9 } }

/* ------------------------------------------------------------------ */
/* Snapshot payload format (packed TLV)                               */
/* ------------------------------------------------------------------ */

#define ROLLBACK_MAGIC 0x4C425242U /* 'BRLB' */

#pragma pack(push, 1)
typedef struct {
    UINT32 Magic;      /* ROLLBACK_MAGIC */
    UINT32 Version;    /* 1 */
    UINT32 EntryCount;
    UINT32 TotalSize;
} ROLLBACK_HEADER;

typedef struct {
    EFI_GUID Guid;
    UINT32 Attributes;
    UINT32 NameBytes;  /* UTF-16LE bytes excluding NUL terminator */
    UINT32 DataBytes;
} ROLLBACK_ENTRY;
#pragma pack(pop)

/* ------------------------------------------------------------------ */
/* Boot-critical variables captured in the snapshot                   */
/* ------------------------------------------------------------------ */

typedef struct {
    CONST CHAR16 *Name;
    EFI_GUID Guid;
} ROLLBACK_VAR;

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))

static CONST ROLLBACK_VAR gRollbackVars[] = {
    { L"SocketMemoryConfig",
      EFI_GUID_INIT(0x98cf19ed, 0x4109, 0x4681, 0xb7, 0x9d, 0x91, 0x96, 0x75, 0x7c, 0x78, 0x24) },
    { L"MemBootHealthConfig",
      EFI_GUID_INIT(0xacd56900, 0xdefc, 0x4127, 0xde, 0x12, 0x32, 0xa0, 0xd2, 0x69, 0x46, 0x2f) },
    { L"SocketIioConfig",
      EFI_GUID_INIT(0xdd84017e, 0x7f52, 0x48f9, 0xb1, 0x6e, 0x50, 0xed, 0x9e, 0x0d, 0xbe, 0x27) },
    { L"SocketCommonRcConfig",
      EFI_GUID_INIT(0x4402ca38, 0x808f, 0x4279, 0xbc, 0xec, 0x5b, 0xaf, 0x8d, 0x59, 0x09, 0x2f) },
    { L"SocketMpLinkConfig",
      EFI_GUID_INIT(0x2b9b22de, 0x2ad4, 0x4abc, 0x95, 0x7d, 0x5f, 0x18, 0xc5, 0x04, 0xa0, 0x5c) },
    { L"SocketPowerManagementConfig",
      EFI_GUID_INIT(0xa1047342, 0xbdba, 0x4dae, 0xa6, 0x7a, 0x40, 0x97, 0x9b, 0x65, 0xc7, 0xf8) },
    { L"SocketProcessorCoreConfig",
      EFI_GUID_INIT(0x07013588, 0xc789, 0x4e12, 0xa7, 0xc3, 0x88, 0xfa, 0xfa, 0xe7, 0x9f, 0x7c) },
    { L"Setup",
      EFI_GUID_INIT(0xec87d643, 0xeba4, 0x4bb5, 0xa1, 0xe5, 0x3f, 0x3e, 0x36, 0xb2, 0x0d, 0xa9) },
    { L"IntelSetup",
      EFI_GUID_INIT(0xec87d643, 0xeba4, 0x4bb5, 0xa1, 0xe5, 0x3f, 0x3e, 0x36, 0xb2, 0x0d, 0xa9) },
    { L"ServerSetup",
      EFI_GUID_INIT(0x01239999, 0xfc0e, 0x4b6e, 0x9e, 0x79, 0xd5, 0x4d, 0x5d, 0xb6, 0xcd, 0x20) },
    { L"PchSetup",
      EFI_GUID_INIT(0x4570b7f1, 0xade8, 0x4943, 0x8d, 0xc3, 0x40, 0x64, 0x72, 0x84, 0x23, 0x84) },
};

/* ------------------------------------------------------------------ */
/* RTC SRAM helpers (I/O ports 0x70/0x71)                             */
/* ------------------------------------------------------------------ */

static inline UINT8 RtcRead(UINT8 Reg) {
    UINT8 Value;
    __asm__ volatile ("outb %0, %1" : : "a"(Reg), "Nd"((UINT16)RTC_INDEX_PORT) : "memory");
    __asm__ volatile ("inb %1, %0" : "=a"(Value) : "Nd"((UINT16)RTC_DATA_PORT) : "memory");
    return Value;
}

static inline VOID RtcWrite(UINT8 Reg, UINT8 Value) {
    __asm__ volatile ("outb %0, %1" : : "a"(Reg), "Nd"((UINT16)RTC_INDEX_PORT) : "memory");
    __asm__ volatile ("outb %0, %1" : : "a"(Value), "Nd"((UINT16)RTC_DATA_PORT) : "memory");
}

/* ------------------------------------------------------------------ */
/* Snapshot access helpers (shared between DXE and PEI)               */
/* ------------------------------------------------------------------ */

static inline UINTN StringBytes(CONST CHAR16 *String) {
    UINTN Length = 0;
    while (String[Length] != 0) Length++;
    return Length * sizeof(CHAR16);
}

static inline VOID CopyBytes(VOID *Destination, CONST VOID *Source, UINTN Count) {
    UINT8 *DestinationBytes = Destination;
    CONST UINT8 *SourceBytes = Source;
    while (Count-- != 0) *DestinationBytes++ = *SourceBytes++;
}

static inline VOID ZeroBytes(VOID *Destination, UINTN Count) {
    UINT8 *Bytes = Destination;
    while (Count-- != 0) *Bytes++ = 0;
}

static inline UINT8 EqualBytes(CONST VOID *Left, CONST VOID *Right, UINTN Count) {
    CONST UINT8 *LeftBytes = Left;
    CONST UINT8 *RightBytes = Right;
    while (Count-- != 0) {
        if (*LeftBytes++ != *RightBytes++) return 0;
    }
    return 1;
}

static inline CONST VOID *FindSnapshotEntry(CONST UINT8 *Snapshot, UINTN SnapshotSize,
                                            CONST EFI_GUID *Guid, CONST UINT8 *Name, UINTN NameBytes,
                                            UINT32 *Attributes, UINTN *DataBytesOut) {
    UINTN Offset;
    if (Snapshot == 0 || SnapshotSize < sizeof(ROLLBACK_HEADER)) return 0;
    {
        CONST ROLLBACK_HEADER *Header = (CONST ROLLBACK_HEADER *)Snapshot;
        if (Header->Magic != ROLLBACK_MAGIC || Header->Version != 1 || Header->TotalSize > SnapshotSize) {
            return 0;
        }
        SnapshotSize = Header->TotalSize;
    }
    Offset = sizeof(ROLLBACK_HEADER);
    while (Offset < SnapshotSize) {
        CONST ROLLBACK_ENTRY *Entry;
        CONST UINT8 *EntryName;
        CONST UINT8 *EntryData;
        if (Offset + sizeof(*Entry) > SnapshotSize) break;
        Entry = (CONST ROLLBACK_ENTRY *)(Snapshot + Offset);
        if (Entry->NameBytes > SnapshotSize - Offset - sizeof(*Entry)) break;
        EntryName = Snapshot + Offset + sizeof(*Entry);
        if (Entry->DataBytes > SnapshotSize - Offset - sizeof(*Entry) - Entry->NameBytes) break;
        EntryData = EntryName + Entry->NameBytes;
        if (Entry->NameBytes == NameBytes &&
            EqualBytes(Guid, &Entry->Guid, sizeof(*Guid)) &&
            EqualBytes(EntryName, Name, NameBytes)) {
            if (Attributes) *Attributes = Entry->Attributes;
            if (DataBytesOut) *DataBytesOut = Entry->DataBytes;
            return EntryData;
        }
        Offset += sizeof(*Entry) + Entry->NameBytes + Entry->DataBytes;
    }
    return 0;
}

#endif /* BIOS_STATE_ROLLBACK_H */
