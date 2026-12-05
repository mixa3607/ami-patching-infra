# BIOS Flash Access Reconnaissance (IMB760 / DPC627-A)

Investigation into whether the ASPEED AST2500 BMC on the Axiomtek IMB760 / Depo DPC627-A can directly access or flash the host BIOS SPI chip (`W25Q256JVFQ`), plus verification of host-side SPI locks and practical automated BIOS flashing paths.

## Verdict

1. **Direct BMC → BIOS SPI flashing is not wired on this board.**
   Both vendor BMC firmwares lack host-BIOS SPI support, there is no BIOS SPI MUX GPIO in the board Device Tree or MegaRAC PDK, and direct AST2500 hardware probes of `SPI1`, `SPI2`, and `FMC CE1` find no flash device.
2. **Direct Linux `flashrom` writes to BIOS SPI are blocked by AMI SMM lock (`BIOS_CNTL = 0xAA`, `BLE=1`, `SMM_BWP=1`).**
3. **Automated software flashing of a live BIOS IS feasible today** via `efibootmgr --bootnext` into the already-present `Boot0002* UEFI: Built-in EFI Shell` + `AFUEFIx64.efi` on `/boot/efi`, monitored remotely via BMC `:8080/frame.jpg` and `/post-codes`.
4. **Remote unbricking of a dead BIOS** still requires external hardware (3.3 V SPI programmer, or a dedicated MCU/FT232H + SPI MUX wired to the BIOS flash clip).

---

## 1. Evidence: BMC-side Firmware Audit

### Axiomtek MegaRAC SP 2.02.76714 (`extracted/megaracsp-bmc/output/`)

- `etc/core_macros`: `CONFIG_SPX_FEATURE_GLOBAL_FLASH_BANKS=0x1` (only BMC FMC bank 0 at `0x20000000`, 32 MiB).
- `etc/core_features`: only `CONFIG_SPX_FEATURE_BIOS_POST_CODE_IPMI_SUPPORT` and `CONFIG_SPX_FEATURE_BIOS_REMOTE_CONTROL` (IPMI/KCS messaging); no host SPI flash feature.
- `/lib/modules/`: no `host_spi_flash.ko` or `host_spi_flash_hw.ko` modules exist.
- `usr/local/lib/libipmipdk.so.2.5.10`: no `PDK_FindBiosDeviceName` or SPI MUX GPIO handlers. `libflash.so` only contains generic AMI SPX optional `dlsym` strings.
- `lib/modules/generic/misc/cpld_hw.ko`: JTAG updater for Lattice MachXO `LCMXO256C` via `/dev/jtag0`, unrelated to BIOS SPI.
- Web UI (`70_web-data/str/EN/fw_update_str.js.gz`): BMC firmware update only.

### Depo OpenBMC 1.0.1 (`extracted/openbmc/output/` & `dpc627-a.dts`)

- `lib/systemd/system/obmc-flash-host-bios@.service` is an unimplemented upstream stub:
  ```ini
  ExecStart=echo Please add custom command for flashing image /tmp/image/%i
  ```
- `dpc627-a.dts` (`gpio-line-names`): contains no BIOS SPI MUX GPIO (only BMC FMC chip selects `FWSPICS1N`/`FWSPICS2N` and host status signals such as `FM_BIOS_POST_CMPLT_BMC_N`).
- `spi@1e630000` (`label = "pnor"`) in `dpc627-a.dts` is untouched `aspeed-ast2500-evb` boilerplate without pinmux/MUX bindings.

---

## 2. Evidence: Live AST2500 Silicon Probe

Read-only register dump and User Mode JEDEC `RDID (0x9F)` probes on the live IMB760 BMC (`3.14.17-ami`):

### Key AST2500 registers

| Register | Physical address | Observed value | Interpretation |
| --- | --- | --- | --- |
| `SCU70` (`HW_STRAP1`) | `0x1E6E2070` | `0xF001929E` | `SCU70[13:12] = 0b01` (`SPI1` Master Mode enabled — **not** `0b11` `SPI1PASSTHRU` — while host boots normally) |
| `FMC+0x00` / `FMC+0x30` | `0x1E620000` / `0x30` | `0x8007002A` / `0x44400000` | CE0 (`0x20000000..0x22000000`) = BMC `W25Q256` (`mtd0` `"fullpart"`) |
| `SPI1+0x00` / `SPI1+0x10` | `0x1E630000` / `0x10` | `0x0000000A` / `0x00000200` | Reset defaults; controller clocked and accepts writes (`0x0001000A` / `0x00000207` readback verified) |
| `SPI2+0x00` / `SPI2+0x10` | `0x1E631000` / `0x10` | `0x0000000A` / `0x00000200` | Reset defaults |

### JEDEC `RDID (0x9F)` probe results (AST2500 User Mode, registers restored immediately)

| Controller / CS | Window | `RDID (0x9F)` response | Result |
| --- | --- | --- | --- |
| `FMC_CE0` | `0x20000000` | `Winbond W25Q256` (from kernel boot log) | BMC SPI flash (32 MiB) |
| `FMC_CE1` | `0x22000000` | `0x55 0x55 0x55` | Empty / floating |
| `SPI1_CE0` | `0x30000000` | `0x00 0x00 0x00 0x00` | No device (MISO low) |
| `SPI1_CE1` | `0x32000000` | `0x00 0x00 0x00 0x00` | No device |
| `SPI2_CE0` | `0x38000000` | `0x00 0x00 0x00 0x00` | No device |
| `SPI2_CE1` | `0x3A000000` | `0x00 0x00 0x00 0x00` | No device |

Because `SCU70[13:12]` is already strapped to `0b01` (SPI1 Master) while the host CPU runs normally from its own BIOS flash, `SPI1` is definitely not in pass-through with the host BIOS flash, and no flash chip responds on `SPI1`, `SPI2`, or `FMC_CE1`.

*(Theoretical physical caveat: only a board-level trace/multimeter check around the BIOS `W25Q256JVFQ` and unpopulated 0 Ω resistors or undocumented MachXO CPLD pins could prove whether an unpopulated debug path exists on the PCB. Software-only probing finds nothing.)*

---

## 3. Evidence: Host-Side PCH SPI Locks & EFI Boot Setup

Inspected live on the host OS (Intel C620 PCH SPI controller `00:1f.5`, PCI ID `8086:a1a4`, BAR0 `0xfe010000`, `spi_intel_pci` / `intel-spi` driver exposing read-only `/dev/mtd0` 32 MiB `"BIOS"`):

| Register | Location | Value | Meaning |
| --- | --- | --- | --- |
| `BIOS_CNTL` | `00:1f.5 +0xDC` | `0xAA` (`10101010b`) | `BIOSWE=0`, **`BLE=1`**, **`SMM_BWP=1`**, **`BILD=1`** |
| `HSFS_CTL` | `BAR0 +0x004` | `0x3F0AE801` | `FLOCKDN=1`, `FDV=1`, `FDOPSS=1` |
| `FREG1_BIOS` | `BAR0 +0x058` | `0x1FFF1000` | BIOS region `0x1000000..0x1FFFFFF` (16 MiB) |
| `PR0..PR4` | `BAR0 +0x084..0x094` | all `0x00000000` | No Protected Ranges configured |
| `BM_RAP` / `BM_WAP` | `BAR0 +0x118` / `+0x11C` | `0x000000DB` / `0x0000005A` | Host CPU has Descriptor read/write permission to Region 1 (BIOS), not Region 2 (ME) |

Key takeaways:

- **Linux `flashrom` cannot write directly** because `SMM_BWP=1` and `BLE=1` restrict BIOS SPI writes to SMM, and no `BiosLock` / `SmmBwp` unlock knob is exposed in the AMI BIOS IFR setup tables.
- **`AFUEFIx64.efi` (`v5.15.00.0064`) works cleanly** via AMI's SMM handler (verified in `/boot/efi/BiosStateLabFlash/afuefi.log` on the lab host: `Verifying Boot Block ... Done / Process completed.`).
- **`Boot0002* UEFI: Built-in EFI Shell`** is already registered in UEFI NVRAM alongside `Boot0001* ubuntu`.

---

## 4. Practical Automated BIOS Flash Options (Live BIOS)

| Method | Works when | Requirements | Complexity |
| --- | --- | --- | --- |
| **`efibootmgr --bootnext 0002` + `startup.nsh` + `AFUEFIx64.efi` on `/boot/efi`** | Host Linux & BIOS alive | Already installed on board; self-deleting `startup.nsh` + monitor via `:8080/frame.jpg` & `/post-codes` | **Lowest (ready now)** |
| **BMC Virtual Media ISO (`cdrom`) + `ipmitool chassis bootdev cdrom`** | BIOS alive (even if OS broken) | Promote/finish `research/native-kvm-vmedia` or use stock MegaRAC vMedia | Medium |
| **`afulnx_64` from Linux host** | Host Linux & BIOS alive | Matching proprietary AMI `afulnx_64` + kernel 6.8 `amifldrv` module | Medium (proprietary kmod) |
| **External hardware SPI programmer + MUX** | **Even when BIOS is bricked** | External FT232H/RP2040 + SPI MUX wired to BIOS `W25Q256JVFQ` | Hardware mod |
