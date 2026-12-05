# MegaRAC SP Virtual Media Architecture & Root-Cause Analysis

Reverse-engineering of the Virtual Media stack on AMI MegaRAC SP 2.02.76714
(ASPEED AST2500, Linux 3.14.17-ami, Axiomtek IMB760 / Depo DPC627-A), using
IDA Pro decompilation of the extracted firmware binaries (`libvmedia.so.2.17.0`,
`rmedia`, `libmediaredir.so.2.7.0`, `cdserverapp`, `hdserverapp`,
`libifc.so.2.42.0`), stock Web UI JavaScript (`images_redirection_imp.js`),
kernel image symbol inspection, and live board verification.

## 1. End-to-End Architecture

```text
Host OS (USB 2.0)
  └── 046b:ff01 AMI Virtual Hub
        ├── 046b:ff20 Virtual CDROM    (4 LUNs: sr0..sr3)
        ├── 046b:ff40 Virtual Floppy   (4 LUNs: sda..sdd)
        ├── 046b:ff31 Virtual HardDisk (5 LUNs: sde..sdi = 4 HD + 1 SD)
        └── 046b:ff10 Virtual Keyboard & Mouse
              ▲
              │ AST2500 USB gadget kernel modules:
              │ usbe.ko, usb1_hw.ko, iUSB.ko, cdrom.ko, floppy.ko, hdisk.ko
              ▼
         /dev/usb (char 100,0)
              ▲
              │ ioctl() SCSI CDB/data + USB attach/detach
              ▼
   ┌───────────────────────────────────────────────────────────┐
   │ cdserverapp  :5120 (TCP) + /var/CDServer (UDS) [4 slots]  │
   │ fdserverapp  :5122 (TCP) + /var/FDServer (UDS) [4 slots]  │
   │ hdserverapp  :5123 (TCP) + /var/HDServer (UDS) [4 slots]  │
   └─────────────────────────▲─────────────────────────────────┘
                             │ 127.0.0.1 TCP iUSB protocol
                             │ (192-byte auth cmd=0xF3, NO token required!)
                             ▼
   ┌───────────────────────────────────────────────────────────┐
   │ rmedia (optional daemon; disabled when rmedia_enable=0)   │
   │  ├── BusyBox mount -t cifs / nfs → /usr/local/rmedia/{cd,fd,hd}/
   │  ├── libvmedia.so: /conf/rmedia.conf, /var/rmedia.toc,    │
   │  │                 /var/rms_{cd,fd,hd}_list               │
   │  └── libmediaredir.so: CDRedir / FloppyRedir / HDRedir    │
   └─────────────────────────▲─────────────────────────────────┘
                             │ SIGUSR1 (10=CD), SIGUSR2 (12=FD), SIGALRM (14=HD)
                             ▼
   IPMIMain / libvmedia.so ← libifc.so (Web RPCs) ← Stock Web UI JS
```

### Independence from `adviserd`

`cdserverapp`, `fdserverapp`, and `hdserverapp` run completely independently of
`adviserd`. Stopping `adviserd` (as `native-kvm` does) leaves all three media
servers healthy, listening on both loopback TCP (`127.0.0.1:{5120,5122,5123}`)
and UNIX sockets (`/var/{CD,FD,HD}Server`), with all virtual USB LUNs already
enumerated on the host.

> Note on port numbers: `rmedia` initializes fallback defaults `5120/5123/5122`,
> then overrides them from `/etc/defconfig/ncml.conf` (`service_configurations`),
> where the actual runtime ports are **CD = `5120`**, **FD = `5122`**,
> **HD = `5123`**.

## 2. Why the Stock Web UI Is So Unstable

Every symptom observed in the stock UI maps directly to concrete bugs in the
firmware and frontend:

### 2.1. Dropdowns randomly appear and disappear (`~`)
- **Browser XHR race (`images_redirection_imp.js`)**: `_begin()` launches
  `getMediaCfg()` and `doRemoteMedia()` (which chains `getRMediaImages()` →
  `getRMediaCfg()` → `loadRMediaImageTable()`) **concurrently without
  synchronization**.
- `loadRMediaImage()` and `reloadRMediaImages()` check
  `MEDIA_CFG_{CD,Floppy,HD}.START_MOUNT != 0` before rendering a `<select>`
  dropdown. If the `getRMediaCfg` chain completes before `getMediaCfg` returns,
  those globals are uninitialized/stale and every free row renders as `~`.
- **Broken row filter (`libifc.so:WebGetRMediaCfg`)**: Before printing slots,
  `WebGetRMediaCfg()` checks `GetMediaMntStatus` sequentially for `rmscd`,
  `rmsfd`, and `rmshd`, setting the starting loop index `v7` to the *first*
  media type whose mount succeeded (`0` = CD, `1` = FD, `2` = HD), then loops
  `v7..2`. If CD is unmounted, CD rows disappear completely; if only HD is
  mounted, CD and FD rows disappear; if CD is mounted and HD is not, HD rows
  still appear.

### 2.2. Stale vs. fresh image lists
- **No dynamic share rescanning**: `/rpc/getrmediaimages.asp`
  (`libifc.so:WebGetRMediaImages`) only reads the cached binary files
  `/var/rms_{cd,fd,hd}_list` (264-byte records). It never scans the mounted
  share.
- `libvmedia.so:Image_Detection()` is only called in three places:
  1. Once when `rmedia` starts up (`main()`).
  2. When a share is explicitly remounted (`RMediaStartAndStop` sets
     `success=100, start=1` and sends `SIGUSR1`/`SIGUSR2`/`SIGALRM`).
  3. Inside `libmediaredir.so` right before and right after a redirection
     session runs (`CDRedir`/`FloppyRedir`/`HDRedir`).
- Adding, renaming, or removing files on the SMB/NFS share is invisible in the
  Web UI until one of those three triggers occurs.
- **Stale list preserved on failed remount**: In `rmedia`'s signal handler
  (`sub_CB54`), if remounting fails (`sub_B980 != 0`), it returns immediately
  **without** unlinking `/var/rms_*_list`. The UI keeps displaying filenames
  from the previous share.
- **Active images vanish from dropdowns**: `Image_Detection()` loads
  `/var/rmedia.toc` and explicitly excludes any filename currently present in
  any slot from `/var/rms_*_list`.

### 2.3. State corruption, dropped commands, and broken mount helpers
- **Truncate-before-read race on `/var/rmedia.toc`**: `SetImageCfgBySec()`
  opens `/var/rmedia.toc` with `fopen(..., "w")` (immediately truncating it to
  0 bytes) before loading `/var/rmedia_def.toc` and dumping the INI, then runs
  `cp -rf /var/rmedia.toc /var/rmedia_def.toc` *outside* the semaphore.
  Meanwhile `GetImageCfgBySec()` takes **no lock at all**; if the UI's 2-second
  poll catches the truncated file, `iniparser_load()` fails and calls
  `On_default_media_file(1)`, resetting slot state.
- **Async-signal-unsafe handler & signal coalescing (`rmedia:sub_CB54`)**:
  `rmedia` runs `umount -l`, `mount`, `Image_Detection`, `pthread_create`,
  `malloc`, and `sleep(2)` directly inside its `SIGUSR1`/`SIGUSR2`/`SIGALRM`
  signal handler. Standard POSIX signals are not queued, so overlapping
  requests of the same media type are silently coalesced or dropped.
- **Swapped FD/HD in `libvmedia.so:CancelMount()`**: Cancelling an in-progress
  `rmshd` mount kills `mount` processes matching `/usr/local/rmedia/fd/`, and
  cancelling `rmsfd` kills `/usr/local/rmedia/hd/`.
- **Broken `libvmedia.so:checkmount()`**: Spawns an unquoted shell command:
  `stat -f <path> > /dev/null & pid=$!; sleep 1; if [ -f /proc/$pid/exe ]; then echo killed; kill -9 $pid; fi;`
  This always sleeps 1 second, breaks on filenames containing spaces or shell
  metacharacters, and treats fast `stat` failures (`ENOENT`, stale handle) as
  "accessible" (`1`).
- **Stale lock files**: `IsRequestInProgress()` creates
  `/var/tmp/rmedia/cmd_in_progress_<type>` files via `safe_system()`; if
  `rmedia` exits abnormally mid-command, the lock file remains.

### 2.4. Kernel 3.14 CIFS is SMB 1.0 (`NT1`) ONLY
Inspection of the decompressed BMC kernel (`kernel.bin`, Linux 3.14.17-ami) and
live `/proc/fs/cifs/DebugData` confirms:
- `CIFS Version 2.02`, `Features:` empty.
- **Zero `smb2_`/`SMB2_` symbols** in `kernel.bin` (`CONFIG_CIFS_SMB2` is
  disabled at kernel build time).
- There is no `/sbin/mount.cifs` or `/sbin/mount.nfs`; `rmedia` invokes BusyBox
  `mount`:
  - CIFS: `mount -t cifs -o nolock[,username=...][,password=...|,guest][,domain=...] "//<ip>/<path>" /usr/local/rmedia/<type>/`
  - NFS: `mount -t nfs -o nolock "<ip>:/<path>" /usr/local/rmedia/<type>/`
- Consequently, BMC CIFS **cannot connect to any modern SMB2/SMB3-only server**
  (Samba 4.11+ or modern Windows) unless SMB 1.0 (`server min protocol = NT1`)
  is explicitly enabled on the server.
- Both `nfs` and `nfs4` are built into the kernel (`/proc/filesystems`), while
  `rmedia`'s BusyBox `mount -t nfs -o nolock` speaks NFSv3 (TCP/UDP,
  portmapper + mountd + nfsd).

## 3. Slot Selection & Attach Modes

### 3.1. Why slot selection feels nonsensical in the stock UI
In `/etc/core_features` and `/etc/core_macros`:
- `CONFIG_SPX_FEATURE_NUM_CD_DEVICES=4`, `NUM_HDD_DEVICES=4`,
  `RMEDIA_MULTI_NO_{CD,FD,HD}_IMAGE_REDIR=4`.
- `CONFIG_SPX_FEATURE_DEDICATED_MEDIA_INSTANCE` is **not enabled**.

The stock UI renders 4 rows per media type (`CD/DVD_0..3`, `Floppy_0..3`,
`Harddisk_0..3`), each containing a dropdown of available images. However,
`IMAGE_INDEX` passed to `/rpc/startredirection.asp` → `MediaExecAPI()` has
**completely opposite meanings for Start vs. Stop**:

| Operation | `START_BIT` | Meaning of `IMAGE_INDEX` | Actual slot chosen |
| --- | --- | --- | --- |
| **Start** | `1` | Index into `/var/rms_{cd,fd,hd}_list` (the image filename!) | **Row selection is ignored!** `MediaExecAPI()` always allocates the first free slot `0..3` where `redirected == 0`, and `{cd,fd,hd}serverapp` independently assigns the first free USB LUN via `getcdfreeinstance_array()`. |
| **Stop** | `0` | Slot index (`IMAGE_TYPE_INDEX`, `0..3`) in `/var/rmedia.toc` | Stops that exact slot. |

Clicking row `CD/DVD_2`, picking an ISO, and clicking Start will actually mount
it on `CD/DVD_0` if slot 0 is free.

### 3.2. Attach modes (`/conf/vmedia.conf`)
- `cdrom_mode`, `floppy_mode`, `hdisk_mode`:
  - `0` = **Attach** (default on this board): USB devices remain attached to
    the host permanently, appearing as empty drives (`0B` / no media) when idle.
  - `1` = **Auto-Attach**: USB devices attach when the first redirection
    connects and detach when the last redirection closes.
  - `2` = **Detach**: USB devices stay detached; redirection attempts fail with
    status `7` (`Media Detach Stage`).
- `power_consumption_enable=1`: Enables USB controller power saving; when a
  redirection connects, `{cd,fd,hd}serverapp` wakes the USB gadget via
  `ioctl(/dev/usb, 0x7FFF55F5)`.

## 4. Exact Supported Image Formats

Images must pass **two** independent gates: filename discovery in
`libvmedia.so:Image_Detection()` and binary header validation in
`libmediaredir.so.2.7.0`.

### 4.1. Filename & directory rules (`Image_Detection`)
- **Top-level directory only** (no subdirectory recursion).
- Extension (`strrchr(name, '.')`) must be **exact length 4** (case-insensitive):
  - **CD/DVD (`type=1`)**: `.iso`, `.nrg`
  - **Floppy (`type=2`)**: `.img`, `.ima`
  - **Harddisk (`type=4`)**: `.img`, `.ima`
- Extensions such as `.raw`, `.bin`, `.vhd`, `.qcow2`, `.dd`, or `.iso.gz` are
  silently ignored.

### 4.2. Binary content validation (`libmediaredir.so.2.7.0`)

| Media Type | Validation function | Binary requirements | Important caveats |
| --- | --- | --- | --- |
| **CD/DVD** | `OpenCDROMImage` (`sub_38E0`, `sub_33E0`) | Seeks to `0x8000` (sector 16), requires ASCII `"CD001"` in the 2048-byte ISO-9660 Primary Volume Descriptor. | Uses `open64`/`lseek64`/`stat64` (`sectors = st_size / 2048`), so **>4 GiB ISOs work**. Pure UDF discs without an ISO-9660 bridge fail (`-2`). `.nrg` only works if raw ISO-9660 starts at offset `0x8000`. |
| **Harddisk** | `OpenHarddiskImage` (`sub_46A8`, `OncheckImageType`) | Reads LBA 0 (512 B) and checks for `"NTFS"` or `"EXFAT"` at offset 3, `"FAT12"`/`"FAT16"` at offset 54, or `"FAT32"` at offset 82. If LBA 0 fails, treats it as an MBR, seeks to **Partition #1's start LBA** (`mbr[454..457]`), and runs the exact same check there. | **Rejects pure GPT images** (`"EFI PART"` at LBA 1), **ext4/Linux raw disks**, hybrid ISOs renamed to `.img` without FAT/NTFS as MBR partition 1, and blank `.img` files (fails with status `12` = `Unable to Open`). Also derives reported capacity from Partition #1's BPB, not total file size. Writable images take `flock(LOCK_EX \| LOCK_NB)`; read-only mode falls back to RO. |
| **Floppy** | `OpenFloppyImage` (`sub_52A0`) | Reads LBA 0 (512 B); requires FAT media descriptor `buf[21] >= 0xF0`, `bytes_per_sector <= 512`, `total_sectors <= 0xB40` (**2880 sectors = 1.44 MiB max**). | Rejects any image larger than 1.44 MiB or without a FAT BPB. |

### 4.3. Redirection status codes (`IMAGE_REDIRECT` in `/var/rmedia.toc`)
- `0` = Stopped / idle
- `1` = Started / Connection Accepted
- `2` = Connection Denied (slot already in use)
- `3` = Login Failed
- `4` = Connection in Use
- `5` = Permission Denied
- `6` = Unknown Error
- `7` = Media Detach Stage (`*_mode=2`)
- `8` = Maximum Users Reached
- `9` = Unable to Connect (to `{cd,fd,hd}serverapp`)
- `10` = Invalid Image
- `11` = Mount Error
- `12` = Unable to Open (failed binary header validation or `open`/`flock`)
- `13` = Server Disconnect / License Expired (`0xF5`)
- `14` = Connection Lost
- `15` = Mount Cancelled by User
- `16` = Device Ejected by Host (SCSI `START STOP UNIT` eject)
- `100` = In Progress

## 5. BMC ↔ Host OS Network Reachability (NCSI Shared-LAN Constraint)

On the IMB760 lab board, the BMC (`bond0`) currently shares the single active
Ethernet port (`shared0p0`) with the host OS via **NCSI**; the dedicated BMC
management port (`dedic0p0`) and secondary host NIC have no carrier.

- Because NCSI shares the same physical NIC uplink, traffic between the BMC IP
  and the host OS IP on that shared port cannot hair-pin back (ARP stays
  `<incomplete>`, 100% packet loss).
- The BMC **can** reach any other machine on the LAN normally.
- Therefore, to host SMB/NFS/HTTP images on the target server's own host OS for
  BMC consumption, either:
  1. Plug a second Ethernet cable into the dedicated BMC port (or secondary
     host NIC on a separate switch port), **or**
  2. Serve test images from another LAN host.

## 6. Architectural Recommendation for `native-kvm`

Inspecting `cdserverapp` (`sub_A368`) and `hdserverapp` (`sub_A280`) revealed a
critical simplification:

> Any local client connecting to **`127.0.0.1:5120`** (CD), **`127.0.0.1:5122`**
> (FD), or **`127.0.0.1:5123`** (HD) and sending the 192-byte (`0xC0`)
> `IUSB    ` local-auth packet (`cmd = 0xF3`, 32-byte header additive checksum
> in byte `11`) is **accepted immediately with zero session token validation**.
> The server automatically wakes/attaches the USB gadget, forwards host SCSI
> CDBs as `IUSB    ` frames over the TCP socket, and cleanly detaches / reports
> NoMedia when the socket closes.

This gives two clear implementation options:

### Option A (Recommended): Native iUSB-over-TCP client in `native-kvm` (bypass `rmedia` completely)
- Implement a clean, minimal iUSB-over-TCP SCSI block responder (CD-ROM 2048 B
  sectors + HD 512 B sectors) connecting directly to `127.0.0.1:5120` and
  `127.0.0.1:5123`.
- Backing stores can be plugged in cleanly:
  - **HTTP/HTTPS Range streaming** (paste any ISO/IMG URL — no SMBv1 or NFS
    needed on the server!).
  - **NFSv3/NFSv4** (kernel already supports both `nfs` and `nfs4`, and we
    control BusyBox `mount` directly without `rmedia`'s bugs).
  - **Local file / browser upload** (for small images like UEFI shells /
    BIOS update FAT images).
- **Eliminates every firmware limitation**: supports raw GPT/ext4/hybrid `.img`
  and UDF `.iso` (no `OncheckImageType` gate), deterministic slot ownership,
  instant live directory listing, no `rmedia.toc` lock races, no `CancelMount`
  swap bug, and no SMBv1 requirement.

### Option B: Control stock `rmedia` directly (skip stock Web UI / `libifc.so`)
- Avoids writing a SCSI responder, but remains permanently bound to:
  - Kernel 3.14 SMB 1.0 (`NT1`) only for CIFS (or NFSv3 only).
  - FAT/NTFS/exFAT-only Harddisk `.img` validation (no GPT/ext4).
  - `rmedia`'s async-signal-unsafe handler and `rmedia.toc` races.
  - No HTTP URL streaming.
