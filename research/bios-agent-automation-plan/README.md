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
| **Dead-BIOS / Stepping-0 Flashing** | **Live-verified** | AST2500 BMC has no SPI wires to host `W25Q256JVFQ` (`research/bios-flash-from-bmc/`). Built and verified external **Orange Pi Zero 3 + `CJMCU-2232HL` + 8-ch NO relay board + dedicated 3.3 V buck + SOIC-16 clip + native `UART5`/`MAX3232` `COM1` logger** (`deno task lab:spi`, see [`research/spi-rig/`](../spi-rig/README.md)). |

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

## 3. Hardware Automation Rig (Verified on Live IMB760)

Because the AST2500 BMC cannot reach the host BIOS `W25Q256JVFQ` SPI chip, we
built and live-verified a zero-desolder external controller on the lab LAN —
full wiring tables, hardware gotchas, and a one-command Orange Pi Zero 3
bootstrap script live in [`research/spi-rig/`](../spi-rig/README.md).

```text
                LAN (SSH via deno task lab:spi)
                             │
                ┌────────────▼────────────┐
                │    Orange Pi Zero 3     │
                │ (Armbian + imb760-spi)  │
                └───┬────────┬────────┬───┘
                    │        │        │
        USB 2.0 HS  │   GPIO │        │ Native UART5 (/dev/ttyS1)
        (480 Mbps)  │  (3.3V)│        │ Pin 8 PH2 TX / Pin 10 PH3 RX
                    ▼        │        ▼
           ┌──────────────┐  │  ┌────────────┐
           │ CJMCU-2232HL │  │  │  MAX3232   │
           │   (Port A)   │  │  │ RS232<>DB9 │
           └──────┬───────┘  │  └─────┬──────┘
                  │          ▼        │ DB9 (115200 8N1)
    3.3V Buck ────┼──►┌────────────┐  ▼
     (K5 NO)      └──►│ 8-ch Relay │ IMB760 Rear COM1
                      │  (NO air-  │ (0x3F8 / ttyS0)
                      │    gap)    │
                      └─────┬──────┘
                            │ Short clip leads (~5-10 cm)
                            ▼
                 SOIC-16 Clip on soldered
                  W25Q256JVFQ (32 MiB)
```

### Verified Electrical & Operational Rules (C620 PCH / Lewisburg)
1. **Hard AC-OFF interlock (`deno task lab:spi`)**:
   - Intel ME/SPS runs on standby power (`S5`) and actively masters the BIOS
     SPI bus even when the host is powered OFF.
   - `lab:spi` enforces `power_plug -> off`, `≤ 1 W` telemetry, a `15 s`
     `3.3V_SB` discharge wait (BMC stays alive ~13 s on PSU bulk caps), and BMC ping-offline check before closing any
     relay, and always reopens all relays in `finally` / shell `trap`.
2. **Zero-desolder galvanic isolation via 8-ch Active-LOW `NO` relay board**:
   - Removing the `JD-VCC ↔ VCC` jumper powers the 5 V relay coils from `JD-VCC`
     while driving optocouplers cleanly from Orange Pi `3.3 V` (`Pin 1`).
   - Six `NO` relay channels (`CLK`, `MOSI`, `MISO`, `CS#`, `VCC`, `GND`) give a
     true physical air-gap during host boot (avoiding `74HC244` clamp-diode
     back-powering). With short clip-to-relay leads (~5–10 cm), IMB760 cold
     boots into Ubuntu Linux in ~57 s with the SOIC-16 clip permanently
     attached.
   - A **dedicated 3.3 V buck (`3.329 V`)** on `K5 NO` replaces `CJMCU-2232HL`'s
     weak onboard LDO (which sagged to `2.57 V` under IMB760 `3.3V_SB` load).
   - `WP#` (Pin 9) and `HOLD#` (Pin 1) stay pulled up by motherboard resistors
     when `VCC` is applied.
3. **Dedicated native `UART5` for `COM1` (off-USB)**:
   - Opening `FT2232HL` Port B (`ftdi_sio`) on Armbian 6.18 `ehci-platform`
     wedged the USB device with `-110` (`ETIMEDOUT`). Moving `MAX3232` to the
     Orange Pi Zero 3 native `UART5` (`PH2`/`PH3` → `/dev/ttyS1` →
     `/dev/ttyIMB760_COM1`) keeps `CJMCU-2232HL` 100% dedicated to `flashrom`
     at 480 Mbps and captures live AMI BIOS + EFI stub output at `115200 8N1`.
4. **Measured flashing speed (`flashrom 1.3.0`, `ft2232_spi`, `W25Q256JV_Q`)**:
   - 10 MHz (`divisor=6`, default) full 32 MiB read: **29.7 s** (15 MHz `divisor=4`: **21.0 s**; 30 MHz `divisor=2` exceeds round-trip timing).
   - Incremental BIOS-only write (`--ifd -i bios`, 64 KiB changed, 10 MHz): **~1m 02s** (`VERIFIED` + bit-perfect readback).
   - Full 32 MiB write from blank `0xFF` (10 MHz): **~3m 43s**; full chip erase (`-E`, 15 MHz): **~6m 30s**.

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

### Phase 4 — Serial Debug Enablement & Hardware SPI/UART Rig (OrangePi) — DONE
- Enabled `Console Redirection` (`Setup:0xa1=1`), `Serial Debug Message Level`
  (`IntelSetup:0xe5=3`), and `Training Messages` (`IntelSetup:0xe7=8`) via
  `lab:bios`; verified live AMI BIOS + EFI stub capture over physical `COM1`
  (`115200 8N1`).
- Built and verified the zero-desolder **Orange Pi Zero 3 + `CJMCU-2232HL` +
  8-ch `NO` relay board + dedicated 3.3 V buck + SOIC-16 clip + native `UART5`
  `MAX3232`** rig (documented with bootstrap script in
  [`research/spi-rig/`](../spi-rig/README.md)).
- Shipped config-driven `deno task lab:spi` (`status`, `relays-off`,
  `test-click`, `probe`, `read`, `write --bios-only`, `uart-tail`,
  `uart-clear`) integrated with `recovery.power_plug` AC-OFF interlock.

### Phase 5 — Autonomous Stepping 0 (`0x606A0` A0 ES1) Bringup Pipeline
- Boot Stepping 0 CPU with `Uncore Debug Print Level = Max` + OrangePi UART
  capture + BMC `/post-codes` to capture the exact hang signature.
- Reverse-engineer the exact failing module in IDA Pro (`SpsPei`, `SiCpuInitPei`,
  `UncoreInitPeim`, or ME/SPS region), build targeted binary patches in
  `firmware/ami-bios/`, and iterate rapidly (~60 s edit -> build -> OrangePi
  SPI flash -> boot -> UART/POST log cycle).
