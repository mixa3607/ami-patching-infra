# Ice Lake-SP Stepping 0 (`0x606A0` / R0 ES1) Bring-Up on Axiomtek IMB760

## Executive Summary

Stock AMI Aptio V1.00 BIOS on the Axiomtek IMB760 (Depo DPC627-A) hangs with
no video output and zero POST codes on the second boot pass whenever an
Intel Ice Lake-SP Stepping 0 (`CPUID 0x606A0`, R0 ES1) CPU is installed — even
after adding the `606A0` microcode (`cpu606A0_plat97_ver0000001F_2019-07-22_PRD_776B0020.bin`)
into the FIT microcode volume.

Through IDA Pro analysis of `UncoreInitPeim`, `MrcPlatformHooksPeim`, `MeUma`,
and `Volume Top File` (SEC) combined with an iterative, autonomous hardware-in-the-loop
bisection over our external SPI flasher + `COM1` UART rig (`research/spi-rig/`),
we isolated the root cause to **a single bit in a single PCU B2P mailbox write**,
controlled by a **standard AMI BIOS Setup default**:

| Item | Detail |
|------|--------|
| Root cause | `UncoreInitPeim` (`sub_FFCC525E` -> `sub_FFCC6CA3` -> `sub_FFC779A1`) reads `SocketProcessorCoreConfig:0xF9` (**`Limit CPU PA to 46 bits`**), which defaults to **`1` (`Enable`)** in stock AMI V1.00 BIOS for legacy Hyper-V compatibility, and sets **Bit 25 (`0x02000000`)** in `PCU_MISC_CONFIG` via PCU B2P mailbox `CMD 6` (`WRITE_PCU_MISC_CONFIG`) during KTI Pass 1. |
| Failure mode | On `606A0` (R0 ES1, microcode `0x0000001F`), setting Bit 25 of `PCU_MISC_CONFIG` causes CPU PCode to hang permanently inside the next **Warm Reset (`0xCF9 = 0x06`)** before releasing x86 Core 0 to execute even POST `0x01`. |
| Clean fix (zero code patches) | 1. Include `cpu606A0_plat97_ver0000001F_2019-07-22_PRD_776B0020.bin` in the FIT microcode container.<br>2. Change default of **`Limit CPU PA to 46 bits`** (`SocketProcessorCoreConfig:0xF9`, IFR Question `4825` / `0x12D9`, NVAR offset `0x2C9B`) from **`1` (`Enable`)** to **`0` (`Disable`)** in `AF516361-BiosDefaults`, `9221315B-BiosDefaults`, and `SetupData`. |
| Verified result | Live 1× `606A0` CPU (6C/12T, 800–3000 MHz, `microcode 0x1f`, 52-bit PA / 57-bit VA) + 16 GiB DDR4-2133 RDIMM boots cleanly through KTI, MRC training, DXE, and Ubuntu 6.8 Linux with `BiosStateLabBridge` operational and zero MCE/hardware errors. |

No binary patches to `UncoreInitPeim` or any other vendor PEIM/DXE module are required.

---

## 1. Baseline Hardware & Symptom

Test configuration:
- **Board:** Axiomtek IMB760 / Depo DPC627-A (Whitley / C620 Lewisburg PCH, AST2500 BMC, AMI Aptio V1.00).
- **CPU:** 1× Intel Ice Lake-SP Stepping 0 (`CPUID 0x000606A0`, 6 cores / 12 threads, 3.0 GHz max) in `CPU0`.
- **Memory:** 1× 16 GiB Samsung DDR4-2133P ECC RDIMM (`M393A2G40DB0-CPB`) in `CPU0_DIMM_B1`.
- **Rig:** External Orange Pi Zero 3 SPI flasher (`lab:spi`) + native `UART5` `COM1` (`0x3F8` @ `115200 8N1`) logger.

Baseline POST sequence on both stock AMI V1.00 (no `606A0` microcode) and `s0-mc0`
(with `606A0` rev `0x1F` microcode added):
1. **Boot Pass 1 (Cold Boot):**
   - SEC: `0x01..0x06`
   - Early PEI: `0x19 0xe0 0x11 0x32 0x31`
   - KTI/UPI: `0xa1 0xa3 0xa3 0xa7 0xa9 0xaa 0xa9 0xab 0xaf`
   - MRC entry & early steps: `0xe0 0xe0 0xb0 (x18) 0x7e 0xc1 0xb1 0xb1 0x7e 0xc2 0x7e 0x7e 0xaf 0xaf`
2. **Hardware Warm Reset fires** (BMC rotates Pass 1 into `Previous Post Codes` and clears `Current Post Codes`).
3. **Boot Pass 2 (after Warm Reset):** `Current Post Codes` remains **empty** (not even `0x01`), no video, power stuck at ~`116–124 W`.

---

## 2. IDA Pro Reverse Engineering Findings

All addresses below refer to extracted AMI Aptio V1.00 PE32 modules from `FV_PEI`
(`61C0F511-A691-4F54-974F-B9A42172CE53`).

### 2.1 `UncoreInitPeim` (`13 UncoreInitPeim`, 1.15 MiB, `RELEASE_VS2015` IA32)

1. **Stepping 0 (`606A0` = `REV_R0`) is already natively supported:**
   - `sub_FFCA2788` (`InitCpuAndRevision`) maps `CPUID(1) >> 4 == 0x606A` to `CpuType = 4` (`CPU_ICXSP`).
   - `sub_FFCA2705` looks up `off_FFD2B755[4]` -> ICX-SP revision table at `0xFFD2B6D0`:
     - `[0]` `cpuid_step=0x0, chop=0xFF -> REV_R0 = 0x120 (288)`
     - `[1]` `cpuid_step=0x4, chop=0xFF -> REV_L0 = 0x0C0 (192)`
     - `[2]` `cpuid_step=0x5, chop=0xFF -> REV_C0 = 0x030 (48)`
     - `[3]` `cpuid_step=0x6, chop=0x03 -> REV_D0 = 0x040 (64)`
     - `[4]` `cpuid_step=0x6, chop=0x02 -> REV_M0 = 0x0D0 (208)`
   - `sub_FFC9A7B2` (`IsSiliconWorkaroundEnabled`) contains a dedicated 65-entry R0 silicon workaround table at `off_FFD2B0C4`, plus 15 explicit `IsCpuAndRevision(CPU_ICXSP, 0x120 / 0x12F)` branches.
   - `RcDebugPrint` format strings are compiled out in this `RELEASE` build (explaining why `SerialDebugMsgLevel` NVRAM settings produced no PEI/MRC serial text).
2. **Exact mapping of the Pass 1 MRC POST trace (`off_FFD2FEFC`, 73-entry CallTable):**
   - `[5]` `0xB0:00` (`sub_FFC2F508`) — `Detect DIMM Configuration`
   - `[6]` `0x7E:02` (`sub_FFC3039B`) — `Pipe Sync AP Data`
   - `[7]` `0xC1:00` (`sub_FFC86225`) — `Check POR Compatibility`
   - `[8]` `0xB1:00` / `0xB1:03` (`sub_FFCB1A3C` -> `sub_FFCB1E75` -> `sub_FFCF39F0`) — `Initialize clocks for all MemSs` (sends PCU B2P `0xA6 SET_MC_FREQ`, writes target frequency `SP0 = 0x087A0000` = DDR4-2133)
   - `[9]` `0x7E:04` — `Pipe Sync SBSP Data` (note: `0xB4` ×3 on 2P Stepping 5 only runs for `socket != BSP` in `sub_FFC30A01`)
   - `[10]` `0xC2:00` (`sub_FFC96EE6`) — `Unlock Memory` (hits R0 WA `S1405762598` -> `WRMSR 0x2E6 = 0`)
   - `[11]/[13]` `0x7E:02`, `0x7E:03` — `Pipe Sync` exits CallTable early because `resetRequired == 2` (`POST_RESET_WARM`)
   - `sub_FFC95B49` (`CheckAndHandleResetRequests`): sets `BIT5 (0x20)` in `BIOSSCRATCHPAD7`, sends `HostResetWarning` (`MeUmaPpi+16`, MKHI `0xF3/0x01`) to Intel ME/SPS, emits `OutputCheckpoint(0xAF, 0x42, 0)`, and invokes `sub_FFC9B860(2)` (`IssueReset` -> Warm Reset `0xCF9 = 0x06`).
3. **KTI `AB:00 .. AF:00` PCU B2P writes (`sub_FFCC4818` `KtiMain`):**
   - `sub_FFCC6CA3` (called after `CAB:00` on Cold Boot `v26[0] == 4`):
     - Line 17: `sub_FFC77AB0(socket, 5, 6, &v9, ~0x04000000, 0x04000000)` — sets **Bit 26** of `PCU_MISC_CONFIG`.
     - Line 21: calls `sub_FFC779A1(*(BYTE *)(KtiHostOut + 2481))` — sets **Bit 25 (`0x02000000`)** of `PCU_MISC_CONFIG` via B2P `CMD 6` and requests a Warm Reset (`sub_FFCC389D(2)`).
   - `sub_FFCC525E` lines 172–179 copy `*(BYTE *)(KtiHostIn + 206)` into `*(BYTE *)(KtiHostOut + 2481)` and cap `MmioHighBase` / `MaxPhyAddrBits = 46` when that flag is `1` — directly matching IFR Question `4825` (`0x12D9`): **`SocketProcessorCoreConfig:0xF9` = `Limit CPU PA to 46 bits`** (stock AMI default = `1 / Enable`).

### 2.2 `MrcPlatformHooksPeim` (`26 MrcPlatformHooksPeim`) & `Volume Top File` (`87 Volume Top File` / SEC)

- `Volume Top File` (SEC) emits `out 0x80, 0x01` at `0xFFFF9640` before checking `CPUID` (`0xFFFFA254` explicitly accepts `step == 0` and `>= 4`) or `BIOSSCRATCHPAD7` warm-reset bit `0x20` (`0xFFFFA2BA`). Therefore, zero POST codes after `0xAF:42` proved the hang happened **inside hardware Warm Reset before x86 Core 0 fetched `0xFFFFFFF0`**.
- `MrcPlatformHooksPeim` installs `MrcPlatformHooksPpi` (GUID `E7A19242-A532-210F-7D3A-42BC17189421`, 120 bytes / 30 DWORDs at `0xFFD5662C`), where:
  - `+64 (0x40)` `PlatformIssueReset(UINT8 resetType)` -> stub returning `11` (`MRC_FUNCTION_NOT_IMPLEMENTED`)
  - `+68 (0x44)` `PlatformCheckpoint(UINT8 major, UINT8 minor, UINT16 port)` -> stub returning `11`
  - `+84 (0x54)` `PlatformFatalError(UINT8 major, UINT8 minor, UINT8 *halt)` -> IPMI SEL logger, returns `11`

This gave us a clean, zero-binary-patch hooking surface in PEI via `NotifyPpi` + CAR-RAM copy + `ReInstallPpi`.

---

## 3. Diagnostic PEIM (`Stepping0DiagPei`) & Hardware Bisection Log

Because `OememPei` (`0A602C5B-05A0-40C4-9181-EDCD891D0003`, last PEIM in `FV_PEI`, 2260 B flat PE32 budget so the adjacent FIT table at `0xFFDD9B80` never shifts) is already used by `BiosStateRollbackPei`, we created a standalone freestanding IA32 XIP-safe diagnostic PEIM:

- Source: [`diag-pei/Stepping0DiagPei.c`](diag-pei/Stepping0DiagPei.c) & [`diag-pei/Makefile`](diag-pei/Makefile)
- Injector: [`inject-diag-pei.ts`](inject-diag-pei.ts) (compiles, runs `genfwFixupIa32`, pads to 2260 B, injects over `OememPei` in `s0-mc0.rom`, verifies IFD + FIT pointer + UEFI tree in ~1 s)

The PEIM initializes `COM1` (`0x3F8`, `115200 8N1`), dumps `CPUID(1)`, `MSR 0x8B` (loaded microcode), `MSR 0x17` (Platform ID), `MSR 0x128` (`CPUBUSNO`), `BIOSSCRATCHPAD0/7/8`, `PCU` B2P registers, and Intel ME/SPS `HFSTS1..6`, and hooks `MrcPlatformHooksPpi` (`+64`, `+68`, `+84`) via `NotifyPpi` + `ReInstallPpi` to trace every `(Major:Minor)` checkpoint and run controlled `0xCF9 = 0x06` Warm Reset bisection tests.

### Experiment Timeline (`v1`–`v8` + `s0-clean`)

| Build | Change / Experiment | Live `COM1` / Host Result | Deduction |
|-------|---------------------|---------------------------|-----------|
| `s0-mc0` | Added `606A0` rev `0x1F` microcode (replacing `606A4`) | Same hang after `0xAF 0xAF` (0 POST codes on Pass 2) | Microcode alone does not fix the hang |
| `diag v1` | Initial `COM1` telemetry dump in `DiagPeiEntry` | `CPUID1=000606A0 UCODE=0000001F PID=00 PMASK=01`, `ME HF1=000F0355`, `LOC_ERR=8000000E` | **100% proved `606A0` rev `0x1F` microcode loaded cleanly** and **ME/SPS is Operational (`ErrorCode=0`)** |
| `diag v2` | Added `NotifyPpi` hook for `MrcPlatformHooksPpi` + pre-reset dump | Captured full Pass 1 trace `CA1:00..CAF:00`, `CE0:10..CB1:03..CC2:00..CAF:01 CAF:42`, `RST=02`, `SP0=087A0000` (DDR4-2133), `SP7=00000030`, `ME2=885AC026` | MRC requested normal DDR4-2133; ME acknowledged `HostResetWarning`; hang occurs right after `RST=02` |
| `diag v3` | Trigger `0xCF9 = 0x06` Warm Reset **before `UncoreInitPeim`** (guarded by CMOS `0x7D`) | **`PRE-MRC WARM OK!`** — survived Warm Reset cleanly, then hung after `UncoreInitPeim` `RST=02` | **Warm Reset itself works on `606A0` + IMB760 + SPS + uCode `0x1F`**; culprit is strictly inside `UncoreInitPeim` |
| `diag v4` | Trigger `0xCF9 = 0x06` right at **`CAF:00`** (end of KTI, before MRC) | **Hung dead right after `POST-KTI CF9=06`** (`SP0=00000000`, `PCU MBD=06000002`) | **MRC / `MC_BIOS_REQ` / `SP7` / `HostResetWarning` are innocent**; culprit is inside KTI (`A1:00..AF:00`) |
| `diag v5` | Bisect KTI: trigger `0xCF9 = 0x06` at **`CAA:01`**, then at **`CAB:00`** | **`@AA01` survived (`MBD=00000000`), `@AB00` survived (`MBD=00000000`)** | Culprit narrowed to the 4 functions between `CAB:00` and `CAF:00`, where `PCU MBD` jumped `00000000 -> 06000002` (`PCU_MISC_CONFIG` bits 25–26) |
| `diag v6` | Clear **bits 25–26 (`~0x06000000`)** of `PCU_MISC_CONFIG` at `AF:00` (`06000002 -> 00000002`) | **Survived `@AF00`, survived MRC `RST=02`, completed Pass 2 MRC, and booted into Ubuntu Linux!** | **Breakthrough:** `PCU_MISC_CONFIG` bits 25–26 caused the Warm Reset hang |
| `diag v7` | Clear **only bit 26 (`~0x04000000`)** (`06000002 -> 02000002`, leaving bit 25 set) | **Hung dead on `RST=02`!** | Bit 26 is innocent; **Bit 25 (`0x02000000`) is the exact culprit** |
| `diag v8` | Clear **only bit 25 (`~0x02000000`)** (`06000002 -> 04000002`, leaving bit 26 set) | **Survived `RST=02`, completed full MRC training (`CB7..CBF..CEE:00`), booted into Ubuntu 6.8 Linux!** | **100% single-bit proof:** Bit 25 (`Limit CPU PA to 46 bits`) is the sole blocker |
| `s0-clean` | **No C hook** (stock `BiosStateRollbackPei`) + `606A0` microcode + NVAR default `SocketProcessorCoreConfig:0xF9 = 0` | **Booted cleanly from erased NVRAM straight into Ubuntu 6.8 Linux (~2 min, `94 W` idle, `Stepping: 0`, `microcode: 0x1f`, `52 bits physical`, `SocketProcessorCoreConfig:0xf9 = 0`, both host SSH and BMC LAN up!)** | **Verified clean zero-code-patch solution!** |

---

## 4. Building a Stepping 0 BIOS Image

`Limit CPU PA to 46 bits = Disable` (`SocketProcessorCoreConfig:0xF9 = 0`) has been
promoted into the standard `firmware/ami-bios/patches/` defaults (`AF516361-BiosDefaults`,
`9221315B-BiosDefaults`, `SetupData`, and `SocketSetup_setup.sct.patch.json`), so
standard builds keep the production microcode set (`606A4` + `606A5` + `606A6`)
while automatically using native 52-bit physical addressing.

To build a standalone Stepping 0 (`606A0`) BIOS image in one command (swapping
`606A4` -> `606A0` rev `0x1F` inside the 1 MiB microcode volume while inheriting
all `firmware/ami-bios/` patches, `BiosStateRollbackPei`, and `BiosStateLabBridge`):

```bash
cd new/tools/deno
deno task ami:build \
  --profile ../../research/stepping0-bringup/profile-s0.yaml \
  --stages export-bin \
  --version s0
```

Supporting artifacts preserved in this directory:
- [`qstm-silicon-unlocks.md`](qstm-silicon-unlocks.md) — full `QSTM` (`606A0` R0 ES1) silicon audit, `CAPID0..5` decode, DDR4-3000 & UPI 11.2 GT/s fuse-bypass patches, `IA32_DEBUG_INTERFACE` / NorthPeak Trace Hub unlock, and FIVR undervolt sweep.
- [`build-qstm-unlock.ts`](build-qstm-unlock.ts) & [`qstm-probe-pei/`](qstm-probe-pei/QstmProbePei.c) — research unlock ROM builder (2-byte `UncoreInitPeim` DDR4/UPI `CAPID` bypass + PEI `0xC80` debug unlock & `COM1` probe).
- [`profile-s0.yaml`](profile-s0.yaml) — standalone `ami:build` profile with `cpu606A0_plat97_ver0000001F_2019-07-22_PRD_776B0020.bin`.
- [`diag-pei/`](diag-pei/Stepping0DiagPei.c) & [`inject-diag-pei.ts`](inject-diag-pei.ts) — reusable `COM1` pre-memory PEI diagnostic hook (`MrcPlatformHooksPpi` tracer + B2P helper).
- [`patches/BiosDefaults-s0.json`](patches/BiosDefaults-s0.json), [`patches/SetupData-s0.json`](patches/SetupData-s0.json), [`build-s0-clean.ts`](build-s0-clean.ts) — archived standalone patch scripts used before `Limit CPU PA to 46 bits = Disable` was promoted into `firmware/ami-bios/patches/`.

---

## 5. Hardware Notes & Open Items

- **Shared BMC NC-SI LAN quirk after AC restore:** IMB760 has no dedicated BMC LAN port; BMC shares an Intel NIC via NC-SI. When AC power is restored via the smart plug and the board immediately auto-powers on the host in early PEI while the AST2500 is still booting Linux, both BMC and host network links can stall until the host is power-cycled via the front-panel button (without cutting AC, so BMC stays up).
- **4-microcode layout note:** All four microcodes (`606A0` + `606A4` + `606A5` + `606A6`) total `1,100,800` B (~52 KiB over the 1 MiB `39DAA42C` container). Keeping Stepping 0 on a dedicated `profile-s0.yaml` avoids putting ES1 microcode in production builds; if all four are ever needed simultaneously, `ami-bios.bin` has 6.49 MiB of free space at `0x01440B68` and 2.11 MiB at `0x01DDD2B8` plus 17 free FIT slots (analogous to the `old/EDK2/microcodes_hole-*.json` approach).
- **Next hardware validation:**
  1. ~~Confirm `s0-clean` (no C hook, erased NVRAM) boots cleanly into Ubuntu Linux.~~ **Done!** Verified clean cold boot from erased NVRAM into Ubuntu 6.8 with both host SSH and BMC LAN online.
  2. ~~Promote `Limit CPU PA to 46 bits = Disable` into `firmware/ami-bios/patches/` and verify both standard and `profile-s0.yaml` builds.~~ **Done!**
  3. ~~Install the second Stepping 0 (`606A0`) CPU in `CPU1` and verify 2P dual-socket UPI + full multi-DIMM boot.~~ **Done!** Cold-booted cleanly on the first attempt with both sockets online (`2× 6C/12T = 24 threads`, 2 NUMA nodes, `18 MiB` L3, `microcode 0x1f` across all 24 threads, `152 W`, both host SSH and BMC LAN up).
