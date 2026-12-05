# Autonomous BIOS Agent Platform & Stepping-0 Bringup Plan (IMB760)

Consolidated technical audit and phased engineering roadmap for giving an AI
agent reliable, repeatable, end-to-end control over the Axiomtek IMB760
(dual LGA4189 Ice Lake-SP, C620 Lewisburg PCH, AMI Aptio V1.00 / Whitley)
BIOS — from day-to-day parameter tuning (memory overclocking + live hardware
timing verification) to automated BIOS reset/recovery and, ultimately,
hardware-in-the-loop bringup of Ice Lake-SP Stepping 0 (`0x606A0` A0 ES1) CPUs.

## 1. Current Baseline (Verified on Live Hardware)

| Capability | Current Status | Key Verified Facts |
| --- | --- | --- |
| **BMC Power & Recovery** | Ready | `deno task lab:power` (AC smart plug + watts telemetry) + native KVM `:8080` (`ami-power-helper` 5-button power control + live status) + IPMI `lanplus`. |
| **BMC Video, Input & POST Codes** | Ready | `:8080/frame.jpg`, `/post-codes` (AST2500 LPC port `0x80` snoop), noVNC RFB/HID. |
| **BMC Virtual Media** | Ready | Native iUSB client in `ami-kvm-server` (`127.0.0.1:5120` CD, `:5123` HD): HTTP/1.1 Range streaming + ≤32 MiB browser upload, raw GPT/ext4/ISO support. |
| **BIOS Setup Read/Write Bridge** | Flashed, needs CLI + 1-boot reset | `BiosStateLabBridgeDxe` is already active on live BIOS (`BiosStateLabState-3f143cec-...` visible in Linux `/sys/firmware/efi/efivars/`), exposing 11 AMI setup varstores including `SocketMemoryConfig` (`Memory Frequency`, `Enforce POR`, `tCL`/`tRCD`/`tRP`/`tRAS`/`tWR`/`tRFC`/`tFAW`/`tCWL`, `Command Timing`) and `SocketMpLinkConfig` (`Uncore Debug Print Level`). |
| **UEFI-Only Reset Defaults** | Patched in ROM pipeline, rollback unpromoted | `firmware/ami-bios/patches/` sets `Boot option filter = UEFI only` (`Setup[0xEF]=0x02`), `Halt on mem Training Error = Disable` (`SocketMemoryConfig[0xC8]=0x00`), `FRB-2 Timer Policy = Power Cycle` (`ServerSetup[0x19]=0x03`), `Memory Boot Health Check = Auto`. `BiosStateRollback{Pei,Dxe}` prototype exists in `research/memory-oc-recovery/` but is not yet promoted. |
| **Live IMC Hardware Timings** | Root cause solved & live-verified | Previous `research/memtimings/read_timings.py` failed because it targeted Cascade Lake PCI config `ff:1e.1`. On Ice Lake-SP (`10nm`), IMC registers live in **64-bit MMIO** (`PCI 8086:3451` `7e:00.1`/`fe:00.1`), `/sys/kernel/security/lockdown` is `[none]`, and live timing registers were verified directly via `/dev/mem`. |
| **Live BIOS Flashing (Host OS)** | Manual today, automatable via Virtual Media | `BIOS_CNTL=0xAA` blocks Linux `flashrom`; `Boot0002* Built-in EFI Shell` + `AfuEfix64.efi` work, and native Virtual Media enables zero-touch UEFI flashing when current BIOS boots. |
| **Dead-BIOS / Stepping-0 Flashing** | Requires external hardware rig | AST2500 BMC has no SPI wires to the host `W25Q256` BIOS flash (proven in `research/bios-flash-from-bmc/`). Requires external OrangePi + SPI MUX + UART hardware rig. |

---

## 2. Deep-Dive Findings by Problem Area

### 2.1. Editing BIOS Parameters from Host OS
- AMI Aptio V stores its main setup variables (`Setup`, `SocketMemoryConfig`,
  `ServerSetup`, etc.) with `NV | BS` (`0x3`) attributes — invisible to Linux
  after `ExitBootServices`.
- `BiosStateLabBridgeDxe` (already injected over unused `AmiRedFishApi` and
  live on the board) serializes all 11 allowlisted varstores into runtime
  variable `BiosStateLabState` (`0x7`) and applies allowlisted byte-range edits
  queued in `BiosStateLabRequest` -> `BiosStateLabResult`.
- **Two missing pieces for agent usability**:
  1. **Single-reboot apply (`AUTO_RESET`)**: `BiosStateLabBridgeDxe` runs in
     DXE *after* PEI/MRC has already read `SocketMemoryConfig`. Today applying
     a memory change requires two boots (boot 1: DXE writes variable -> Linux;
     boot 2: PEI/MRC trains with new value). Adding an optional `AUTO_RESET`
     flag in `BiosStateLabRequest` so `BridgeEntry()` calls
     `Runtime->ResetSystem(EfiResetWarm, EFI_SUCCESS, 0, NULL)` immediately
     after applying changes cuts every experiment cycle in half.
  2. **First-class Deno CLI (`tools/deno/lab/bios.ts`)**: Replace the
     quarantined Python prototype (`research/bios-state-lab/bios_state_lab.py`)
     with a typed Deno CLI (`deno task lab:bios`) that:
     - decodes live `BiosStateLabState` from the host against the extracted
       IFR registry;
     - reads/writes settings by human name (e.g. `SocketMemoryConfig / Memory Frequency`,
       `tCL`, `tRCD`, `tRP`, `tRAS`, `Uncore Debug Print Level`);
     - computes diffs, writes `BiosStateLabRequest`, reboots via IPMI, monitors
       `/post-codes` + `/frame.jpg`, verifies `BiosStateLabResult`, and dumps
       post-boot live IMC timings in one atomic transaction.

### 2.2. Automated BIOS Reset & Unattended Memory OC Recovery
- **Why CMOS clear alone fails on AMI Aptio V** (proven in
  `research/memory-oc-recovery/MEMORY_OC_RECOVERY.md`):
  - The real live setup values live in the SPI NVAR store (`0x1000000` and
    `0x1080000`, `FA4974FC`), and F9 "Restore Defaults" loads `StdDefaults`
    inside that same store.
  - Clearing RTC CMOS does **not** erase the SPI NVAR store.
  - Stock `Bds` contains `SetIpmiBootOptionPriorities`, which runs in **DXE**
    — too late if bad memory timings hang in **PEI/MRC** (`0xb0..0xd3`).
- **Two-layer solution**:
  1. **Promote `BiosStateRollbackPei` + `BiosStateRollbackDxe`** into
     `firmware/ami-bios/` (using the verified late-FV injection + `genfw_fixup`
     + early depex technique documented in `MEMORY_OC_RECOVERY.md`):
     - On 3 consecutive failed boots (FRB-2 Power Cycle or agent IPMI cycle),
       `BiosStateRollbackPei` runs *before* `UncoreInitPeim` and restores the
       last known-good `SocketMemoryConfig` snapshot.
     - **IPMI-triggered pre-memory BIOS Reset**: Extend `BiosStateRollbackPei`
       (or a companion early PEIM) to check IPMI `Get System Boot Options`
       (NetFn `0x00`, Cmd `0x09`, Boot Flag `CMOS Clear` bit 7) via KCS /
       `PeiIpmiInitialize` *before* MRC. When set, it forces a rollback or
       clean restore from patched UEFI-only `StdDefaults`, giving the agent
       a deterministic one-command remote BIOS reset (`ipmitool chassis
       bootparam set bootflag none options=clear-cmos` + power cycle) that
       always lands straight back in UEFI Linux without Legacy/CSM fallback.
  2. **Zero-touch UEFI BIOS Flashing via Native Virtual Media**:
     - Package a tiny FAT32 EFI boot disk image containing `\EFI\BOOT\BOOTX64.EFI`
       (UEFI Shell), `startup.nsh`, `AfuEfix64.efi`, and the target `.rom`.
     - Agent uploads it via `POST /vmedia/upload?drive=hd` (or streams via HTTP),
       sets `ipmitool chassis bootdev disk options=efiboot` (or `efibootmgr
       --bootnext`), reboots, watches `/frame.jpg` + `/post-codes`, and ejects
       on completion.

### 2.3. Reading Real Ice Lake-SP Hardware Memory Timings (Solved)
- **Why the old branch failed**: `research/memtimings/read_timings.py` read
  Cascade Lake PCI config `0000:ff:1e.1`. Ice Lake-SP (`10nm`, `i10nm_edac`)
  moved all IMC channel registers into 64-bit MMIO.
- **Verified live address discovery on IMB760**:
  - Socket 0: PCI `0000:7e:00.1` (`8086:3451`):
    - `MMIO_BASE = (cfg32[0xD0] & 0x1FFFFFFF) << 23` → `0x0000c6000000`
    - `IMC[0..3]` = `MMIO_BASE + ((cfg32[0xD8 + 4*i] & 0x7FF) << 12)`
      (`0xc6100000`, `0xc6180000`, `0xc6200000`, `0xc6280000`)
  - Socket 1: PCI `0000:fe:00.1` (`8086:3451`):
    - `MMIO_BASE` → `0x0000fb800000`
    - `IMC[0..3]` → `0xfb900000`, `0xfb980000`, `0xfba00000`, `0xfba80000`
  - **Channel aperture inside each IMC**: Channel 0 = `+0x20000`, Channel 1 =
    `+0x24000` (`0x4000` stride).
  - **DIMM population (`DIMMMTR_0/1`)**: `+0x080c` / `+0x0810` (populated
    `CPU0_DIMM_B1` at `0xc612480c = 0x000c9050`, `CPU1_DIMM_F1` at
    `0xfba2480c = 0x000c9050`).
  - **Live timing register bank (`+0x2864 .. +0x2920`)** — already read live
    via `/dev/mem` (`lockdown=[none]`) on DDR4-2133P (`15-15-15-36`) DIMMs:
    - `+0x28a4`: `0x180b0404` (`tFAW=24`, `tRRD`/`tWTR`)
    - `+0x28a8`: `0x140b0202` (`tRTP`/`tWR`)
    - `+0x28b8`: `0x00000f0f` (`tRCD_RD=15`, `tRCD_WR=15`)
    - `+0x28bc`: `0x000e0402`
    - `+0x28c0`: `0x000e000f` (`tCL=15`, `tCWL=14`)
    - `+0x28c8`: `0x2400320f` (`tRAS=36`, `tRC=50`, `tRP=15`)
    - `+0x2878`/`+0x287c`: `tRFC=384` cycles (`0x180`)
    - `+0x2870`/`+0x2874`: `tREFI`
- **Next step**: Cross-check every exact bitfield in `+0x2864..+0x2920` and
  live DDR clock (`MC_BIOS_DATA` in PCU) against `UncoreInitPeim` in IDA Pro
  (or Intel 10nm Server EDS), then ship a small zero-dependency C/Deno tool
  (`deno task lab:timings --json`) that reports real frequency, per-channel
  primary/secondary/tertiary timings, and DIMM geometry directly from Linux.

### 2.4. Stepping 0 (`0x606A0` Ice Lake-SP A0 ES1) Bringup Analysis
Why adding microcode alone still hangs on Stepping 0:
1. **Production Whitley Reference Code (`UncoreInitPeim`, `SiCpuInitPei`,
   `SpsPei`, `CpuMpPei`)**:
   - `IMB760 V1.00` (May 2022, Intel Wilson City release tree) targets later
     steppings (`606A4` L0, `606A5` C0, `606A6` D0). Production Whitley MRC/KTI
     often removes or gates `A0_REV_ICX` (`stepping == 0`) silicon workarounds
     or asserts on unsupported stepping.
2. **ME / SPS Firmware (`pmc_fw_lbg_c1-20ww11a`, Lewisburg C620 SPS 4.x)**:
   - SPS/ME enforces platform/CPU strap compatibility before and during early
     PEI. Stepping 0 ES1 CPUs frequently require either an earlier ES-era SPS
     build, ME HAP/disabled-ME testing, or FIT/microcode table alignment.
3. **Key Diagnostic Breakthrough Already Present in Stock BIOS**:
   - `UncoreInitPeim` (1.15 MiB) retains **14,327 printable MRC/KTI debug
     strings** (`DdrPreTrainingInit`, `Early CMD/CLK Training`, `Full MRC
     Duration`, etc.).
   - `SocketMpLinkConfig[0x0B]` exposes **`Uncore Debug Print Level`**
     (`0x1..0xF`), and IPMI **SOL** is already enabled (`38.4 kbps`, ch 1).
   - Combining **AST2500 `/post-codes`** (LPC port `0x80`) + **COM1/SOL UART
     capture** will immediately reveal the exact failure boundary on Stepping 0:
     - `0x00` (no POST codes at all) → ME/SPS, FIT, microcode, or power-sequencing block before x86 reset vector;
     - `0x01..0x3f` → SEC / early PEI (`AmiCpuPeiPreMem`, `SpsPei`, `SiCpuInitPei`);
     - `0xa1..0xaf` → KTI / UPI link training;
     - `0xb0..0xd3` → MRC memory training.

---

## 3. Hardware Automation Rig Design (OrangePi + SPI MUX + UART)

Because the AST2500 BMC cannot reach the host BIOS `W25Q256JVFQ` SPI chip, an
autonomous dead-BIOS unbrick and Stepping-0 iteration loop requires a small
external hardware controller sitting beside the board on the same LAN.

```text
                LAN (SSH / HTTP API)
                         │
                 ┌───────▼────────┐
                 │    OrangePi    │
                 │ (Linux + API)  │
                 └───┬────┬────┬──┘
                     │    │    │
       SPI0 (3.3V)   │    │    │  GPIO (MUX_SEL, VCC_EN, CMOS_CLR)
      /dev/spidev0.0 │    │    │
                     │    │    │  USB-UART (FTDI)
                     ▼    │    ▼
          ┌───────────────┴──┐  ┌─────────────────────┐
          │ 3.3V SPI Bus MUX │  │ IMB760 COM1 / UART  │
          │ (TS3A27518E or   │  │ (PEI/MRC debug log) │
          │  SN74CB3Q3257)   │  └─────────────────────┘
          └────┬─────────┬───┘
               │         │
         PCH SPI       W25Q256JVFQ (32 MiB BIOS Flash,
         pads          socketed or breakout ribbon)
```

### Critical Electrical & Operational Rules (C620 PCH / Lewisburg)
1. **Never flash while AC standby (`3.3V_SB`) is energized**:
   - Intel ME/SPS runs on standby power (`S5`) and actively masters the BIOS
     SPI bus even when the host is powered OFF.
   - Always power down AC completely via `deno task lab:power off` (wait 5 s
     for `3.3V_SB` rails to bleed to 0 V) before switching the MUX to OrangePi.
2. **Isolate Flash VCC to prevent back-powering the motherboard**:
   - Feeding 3.3 V directly onto an in-circuit `W25Q256` VCC pin back-powers
     the entire C620 `3.3V_SB` rail (>300 mA), browning out the programmer and
     waking ME.
   - **Clean hardware fix**: Desolder `W25Q256JVFQ` onto a small interposer /
     socket PCB with:
     - 1× 3.3 V quad/6-channel high-speed analog bus switch (**`TS3A27518E`**
       or **`SN74CB3Q3257`**) switching `CS#`, `CLK`, `MOSI/IO0`, `MISO/IO1`
       (and `IO2/WP#`, `IO3/HOLD#` if quad-read is used by PCH — **`TS3A27518E`**
       handles all 6 signals in one chip!).
     - Dual-supply ORing / P-FET switch for flash `VCC` (switched between
       motherboard `3.3V_SB` in Run mode and OrangePi clean 3.3 V LDO in
       Flash mode, with 100 nF decoupling cap right at the flash).
     - Keep SPI traces short (<8–10 cm) and include 22–33 Ω series damping
       resistors on `CLK`/`IO0..3` so PCH 48 MHz quad-SPI stays rock-solid.
3. **Flashing speed (`flashrom` on OrangePi)**:
   - Full 32 MiB write/verify at 16–20 MHz: ~35–50 s.
   - Incremental BIOS-only write (`flashrom -p linux_spi:dev=/dev/spidev0.0,spispeed=20000 --ifd -i bios -w new.rom` — skips unchanged 4 KiB/64 KiB sectors): **~5–15 s per iteration**!
4. **Optional extras on OrangePi GPIOs**:
   - 1× `PC817` optocoupler across `JCMOS` (hardware CMOS clear pulse if ever needed).
   - FTDI USB-UART wired to IMB760 `COM1` header (continuous ring-buffer logger exposed over SSH/HTTP alongside BMC `/post-codes`).

---

## 4. Phased Implementation Roadmap

### Phase 1 — Live IMC Timing Reader (Zero risk, 100% software, immediate win)
- Confirm exact bitfield layout of Ice Lake-SP MMIO timing registers
  (`+0x2864..+0x2920`) and DDR clock ratio (`MC_BIOS_DATA`) against
  `UncoreInitPeim` in IDA Pro.
- Ship `tools/deno/lab/timings.ts` (or tiny static Linux C helper invoked via
  `deno task lab:timings`) outputting JSON: per-socket, per-IMC, per-channel
  DIMM info, real DDR MT/s, `tCL`, `tRCD`, `tRP`, `tRAS`, `tRC`, `tCWL`,
  `tRFC`, `tREFI`, `tFAW`, `tRRD_S/L`, `tWTR_S/L`, `tWR`, `tRTP`, Command Rate.
- Verify against the live IMB760 host (both populated channels `CPU0_DIMM_B1` &
  `CPU1_DIMM_F1`).

### Phase 2 — First-Class BIOS Parameter CLI & 1-Boot Bridge (`lab:bios`)
- Add `AUTO_RESET` request flag to `firmware/ami-bios/components/bios-state-lab-bridge/`
  so PEI-consumed changes (`SocketMemoryConfig`, etc.) apply in 1 reboot.
- Port `research/bios-state-lab/` into `tools/deno/lab/bios.ts` (`deno task
  lab:bios dump|get|set|diff|apply`) with full IFR registry lookup + live
  post-boot verification (POST codes, `BiosStateLabResult`, `lab:timings`).
- Add one-command memory OC experiment runner (`snapshot -> apply -> reboot ->
  verify timings + quick memtester -> auto-log results`).

### Phase 3 — Automated BIOS Reset, OC Rollback & Zero-Touch UEFI Flash
- Inspect `Bds:SetIpmiBootOptionPriorities`, `CmosPei`, and `NvramPei` in IDA
  Pro to verify exact stock IPMI `clear-cmos` behavior.
- Promote `BiosStateRollbackPei` + `BiosStateRollbackDxe` into
  `firmware/ami-bios/profile.yaml`, adding pre-memory IPMI `clear-cmos` flag
  detection so remote BIOS reset works even on a non-booting OC config and
  always restores patched UEFI-only defaults.
- Build `deno task lab:bios-flash` using our new Native Virtual Media (`POST
  /vmedia/upload`) + FAT32 `startup.nsh`/`AfuEfix64.efi` image + IPMI boot
  override + `/frame.jpg` & `/post-codes` monitoring.

### Phase 4 — Serial Debug Enablement & Hardware SPI/UART Rig (OrangePi)
- Enable `Uncore Debug Print Level` + `Console Redirection` via `lab:bios` and
  verify full PEI/MRC/KTI serial output over IPMI SOL and/or physical `COM1`.
- Inspect IMB760 `W25Q256JVFQ` package/footprint and build the OrangePi +
  `TS3A27518E` SPI MUX + FTDI UART rig.
- Expose a tiny `lab:spi` CLI (`backup`, `flash --bios-only`, `uart-tail`)
  integrated with `lab:power` (enforcing AC-OFF before SPI MUX switch!).

### Phase 5 — Autonomous Stepping 0 (`0x606A0` A0 ES1) Bringup Pipeline
- Boot Stepping 0 CPU with `Uncore Debug Print Level = Max` + OrangePi UART
  capture + BMC `/post-codes` to capture the exact hang signature.
- Reverse-engineer the exact failing module in IDA Pro (`SpsPei`, `SiCpuInitPei`,
  `UncoreInitPeim`, or ME/SPS region), build targeted binary patches in
  `firmware/ami-bios/`, and iterate rapidly (~60 s edit -> build -> OrangePi
  SPI flash -> boot -> UART/POST log cycle).
