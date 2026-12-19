# Ice Lake-SP R0 ES1 (`QSTM` / `0x606A0`) Silicon Audit & Fuse-Bypass Research

## Executive Summary

Following the clean Stepping 0 (`CPUID 0x606A0`, R0 ES1) 2P bring-up documented in
[`README.md`](README.md), we audited the undocumented **`QSTM`** dual-socket ES1 CPUs on
the Axiomtek IMB760 (C621A PCH, SPS `4.4.3.263`, AMI Aptio V1.00) and tested which
silicon/SKU limits are enforced in hardware vs. pure software checks in `UncoreInitPeim`.

With **three single-byte patches** in `UncoreInitPeim` plus a freestanding PEI probe
([`QstmProbePei.c`](qstm-probe-pei/QstmProbePei.c), built via [`build-qstm-unlock.ts`](build-qstm-unlock.ts)),
we unlocked **three fused/disabled platform capabilities simultaneously** and verified them live in Linux:

| Capability | Stock `QSTM` Fuse / Limit | Bypass Mechanism | Verified Live Hardware Result |
|------------|---------------------------|------------------|-------------------------------|
| **DDR4 Memory Speed** | `CAPID1[29:26] = 2` → clamped to **DDR4-2666** (plus MRC ODT-table bug `FTL=EF:06` on cold/fast boot at odd enum `DDR4-3000`) | 2× 1-byte patches in `UncoreInitPeim`: `+0x8535F` (`76 03 → EB 03` at VA `0xFFCB1983`) + `+0x4A29E` (`76 18 → EB 18` at VA `0xFFC768C2`) | **DDR4-3000** (`1500 MHz`, `30×100`, `22-22-22-52 1N`, `tRC=71`, `tCWL=20`), **`0` ECC CE/UE** (`i10nm_edac`) |
| **UPI Interconnect Speed** | `CAPID2[29] = 1` → **11.2 GT/s** fused off (max **10.4 GT/s**) | 1-byte patch `UncoreInitPeim +0xDC734` (`74 05 → EB 05` at VA `0xFFD08D58`) + `SocketMpLinkConfig:0xf=2` | **UPI 11.2 GT/s** on all 4 active links (`7e:02.0/03.0`, `fe:02.0/03.0 +0xD4 = 0x06`), hardware PMU `uncore_upi_0/1` = **`1,400 MHz kfclk` (`11.20 GT/s`)** on both sockets, `0` MCE |
| **Silicon Debug & NorthPeak Trace Hub** | `IA32_DEBUG_INTERFACE (0xC80) = 0xC0000000` (`ENABLE=0, LOCK=1`); NorthPeak hidden by `16 IioInit` | Set `0xC80[0] = 1` in PEI before DXE locks it (`QstmProbePei`) | **`cpu0/1 0xC80 = 0xC0000001`** (`ENABLE=1`); **Intel Ice Lake NorthPeak (`00:02.4` & `80:02.4`)** unhidden and active under Linux `intel_th_pci` (`/sys/bus/intel_th/devices/0-{dcih,gth,lpp,msc0,msc1,rtit,sth}`) |
| **Turbo / C-States / Idle Power** | Stock BIOS defaults disable MWAIT/C6, capping scalar 1C/2C turbo to `2.7 GHz` | 11 `SocketPowerManagementConfig` BIOS tunes (`MWAIT=1, C6=1, EET=Off, EPP=Perf, EPB=Perf, cTDP Lock=0, RAPL Lock=0`) | **`intel_idle` C6 active** (idle wall power `145 W`), **1C/2C scalar & light AVX2 unlocked to `3.0 GHz`** (`+11.1%`), `MSR 0x64B` & `MSR 0x610` unlocked in Linux |
| **Per-Core & Mesh FIVR Undervolt** | Stock ES1 guardband `~0.970 V` @ `2.5 GHz` 6C AVX-512 FMA | Runtime `MSR 0x150` (`cmd 0x11`) Domain 0 (per-core) & Domain 2 (Mesh) | **S0 survived down to `-220 mV`** (`0.7549 V`, `87.5 W → 66.3 W`, `-24.2%`, `0` MCE); **S1 hung at `-180 mV`** (both sockets stable at **`-120 mV`**: `93.7 W → 80.1 W`, `51 °C`, `0` MCE) |
| **Hardware Intel TSX (RTM)** | Disabled on newer retail microcodes via `IA32_TSX_CTRL (0x122)` | Native to `606A0` uCode `0x1F` (`0x122` / `0x10F` `#GP`, `IA32_ARCH_CAPABILITIES = 0x0B`) | **10,000 / 10,000 RTM transactions committed, `0` aborts** |

---

## 1. `QSTM` (`0x606A0` R0 ES1) Hardware & Fuse Dossier

Measured across dual `QSTM` CPUs (`CPU0` + `CPU1`, 6C/12T each = 12C/24T total, 18 MiB L3 per socket, `microcode 0x1f`, 1× 16 GiB Samsung `M393A2G40DB0-CPB` DDR4-2133P 2R ECC RDIMM in `CPU0_DIMM_B1`):

### 1.1 `CAPID0..5` Fuse Decode (`7f:1e.3` / `ff:1e.3`, PCU Fun 3)

| Register | Offset | `QSTM` (`606A0` R0) | Key Decoded Fields |
|----------|--------|---------------------|--------------------|
| `CAPID0` | `+0x84` | `0x001083F9` | 2S capable, HT enabled (`bit 12 = 0`), SKU class `6` (Gold/Platinum tier) |
| `CAPID1` | `+0x88` | `0x0AC000C3` | **`[29:26] = 2` → fused max DDR4 = `2666 MT/s`** (table `0xFFD2A6EC` in `UncoreInitPeim`; `0 = 3200` on `606A5`) — **pure software clamp!** |
| `CAPID2` | `+0x8C` | `0x26000000` | **`[29:28] = 10b` → `11.2 GT/s` UPI fused off (`10.4 GT/s` max)** — **pure software clamp!** `[26:25] = 11b` → UPI Port 2 disabled (2× 20-lane active links per socket: `7e:02.x` & `7e:03.x`) |
| `CAPID3` | `+0x90` | `0x07800000` | All 4 IMCs (8 DDR4 channels/socket) + full ECC/RAS enabled |
| `CAPID4` | `+0x94` | `0x04000C00` | `[7:6] = 0` → 16-core LCC/MCC die (`3` XCC on `606A5`), `bit 28 = 0` (`OC_BINS = 0`), `bit 26 = 1` (TME/MK-TME) |
| `CAPID5` | `+0x98` | `0x6B1FE1FB` | HWP (`bit 25 = 1`), full ADDDC/SDDC/ECC RAS (`bits 3, 4, 29`) |
| Active Cores | `+0x9C/+0xAC/+0xD0/+0xE0` | S0 `0x62A4`, S1 `0x7016` | 6 active / 10 hard-fused harvested cores on the 16-core die across all 4 PCU Fun 3 masks |
| Active IIO | `+0xBC` | `0x37` | 5 active PCIe/IIO stacks (`0, 1, 2, 4, 5` = 64 Gen4 lanes/socket) |

### 1.2 Hard Silicon / SPS Ceilings (Verified Immovable)

- **BCLK:** Locked at `100.000 MHz` (`TSC = 2199.95 MHz`) in SPS `4.4.3.263` (`IccHwSku = 0`, `PID_ICC` SAI-locked).
- **Core / Mesh Ratio Overclocking:** Hard-fused off (`OC_BINS = 0`, `MSR 0x194 = 0`, `CAPID4[28] = 0`). `MSR 0x150 cmd 0x01` reports `ratio_oc = 0` for Core (`max = 30x`) and Mesh (`max = 22x`); `cmd 0x11` ratio writes return `st = 0x05`. `MSR 0x1AD`/`0x1AE`/`0x620` only apply downward (`24x` Core, `16x` Mesh confirmed).
- **Core Count:** All 4 PCU Fun 3 resolved/fused core masks match identically (`0x62A4` on S0, `0x7016` on S1); harvested cores cannot be unlocked in firmware.
- **ISST Write Mailbox Quirk on R0 ES1:** Even with `SocketPowerManagementConfig:0x7=1` and `0x9=0` (`MSR 0x64B = 0x00000000` unlocked in Linux), `intel-speed-select` write commands (`core-power enable`, `turbo-freq enable`, `set-config-level`) fail on `QSTM` PCode (`WRITE_PM_CONFIG` / `CLOS_PM_QOS_CONFIG`), while read-only ISST exposes 5 fused profiles (`L0..L4`, with an ES placeholder `TjMax = 125 °C` on SST-BF vs. `105 °C` real `MSR 0x1A2`).

---

## 2. Firmware Patches & Build Pipeline (`qstm-unlock`)

[`build-qstm-unlock.ts`](build-qstm-unlock.ts) builds `firmware/ami-bios/build/qstm-unlock/IMB760_BIOS_AMI_mixa3607_mod-qstm-unlock.rom` directly on top of the clean `s0-clean` Stepping 0 image without shifting the FIT table (`@ 0x1DD9B80`):

1. **DDR4 `CAPID1` Clamp Bypass (`UncoreInitPeim`, GUID `D71C8BA4-4AF2-4D0D-B1BA-F2409F0C20D3`, offset `+0x8535F`, VA `0xFFCB1983`):**
   - In `sub_FFCB1937`, MRC compares the requested DDR4 frequency enum against the `CAPID1[29:26]` lookup table (`0xFFD2A6EC`, returning `2666 MT/s` for `QSTM`) and clamps down if exceeded (`76 03`, `jbe +3`).
   - Patching `76 03 → EB 03` (`jmp +3`) skips the software clamp. The `QSTM` IMC PLL natively locks to **DDR4-3000 (`30×100`)** with zero hardware restriction (and likely `3200+` with a higher-binned RDIMM; our 4Gb Samsung D-die 2133P DIMM tops out at `3000` even on `606A5`).
2. **UPI `CAPID2` Clamp Bypass (`UncoreInitPeim`, offset `+0xDC734`, VA `0xFFD08D58`):**
   - In `sub_FFD08CE5`, KTI checks `CAPID2[29:28]` (`70385804` / `0x0432008C`) before allowing manual `SocketMpLinkConfig:0xf = 2` (`11.2 GT/s`) and returns `-1` if `bit 29 == 1` (`74 05`, `jz +5`).
   - Patching `74 05 → EB 05` (`jmp +5`) forces `sub_FFD08CE5` to return `0` (`SUPPORTED`). The `QSTM` UPI PLL natively trains all 4 links at **`11.2 GT/s`**!
3. **MRC ODT Odd-Frequency Cold-Boot Fix (`UncoreInitPeim`, offset `+0x4A29E`, VA `0xFFC768C2`):**
   - `sub_FFC769C5` (`GetOdtValue`) searches a 72-entry ODT table (`unk_FFD2A02C`) containing **only even MRC frequency enums** `[8, 10, 12, 14, 16, 18]` (`1866..3200`).
   - `sub_FFC772A4` properly rounds `DDR4-3000` (odd enum `17`) up to `18` (`3200`), but `sub_FFC76871` then executes `if ((v9 & 0x1F) > a4)` (`76 18`, `jbe +0x18`), replacing `18` with the NVRAM-stored odd enum `17` on every subsequent cold/fast boot → missing `unk_FFD2A02C` → `OutputWarning(0xEF, 6)` → `PromoteWarnings` fatal halt **`FTL=EF:06`**.
   - Patching `76 18 → EB 18` (`jmp +0x18`) keeps the properly rounded even table key (`18`), fixing `FTL=EF:06` permanently across cold DC power cycles and fast boots.
4. **PEI Debug Unlock & Hook ([`qstm-probe-pei/QstmProbePei.c`](qstm-probe-pei/QstmProbePei.c)):**
   - Replaces `OememPei` (`0A602C5B-05A0-40C4-9181-EDCD891D0003`, `1600 B <= 2260 B` flat PE32 budget).
   - Reads `IA32_DEBUG_INTERFACE (0xC80)` in early PEI (where `QSTM` leaves it unlocked: `0x80000000`), sets `Bit 0 (ENABLE = 1)` -> `0x80000001`, prints strictly read-only PCU/MSR status to `COM1`, and hooks `MrcPlatformHooksPpi` (`IssueReset` + `FatalError`) for live `COM1` visibility.
   - When `15 SiCpuInitDxe` later locks `0xC80` (`LOCK = 1`), `ENABLE = 1` persists (`0xC0000001`), and `16 IioInit` (`sub_7524`, line 199: `if ((__readmsr(0xC80) & 1) == 0) hide_northpeak()`) leaves **Intel Ice Lake NorthPeak (`00:02.4` and `80:02.4`)** visible to the OS.

### Important MRC Quirks Discovered During Bring-Up

1. **Why `DDR4-3000` passed once then failed on the next cold boot (`FTL=EF:06`) before patch #3:**
   - On the initial transition from `DDR4-2133` (`enum 10`), `a4` (`socket.maxFreq`) was still even, so `sub_FFC76871` didn't corrupt the ODT lookup key; once `DDR4-3000` saved odd `enum 17`, any subsequent cold DC power cycle or `Fast Boot = 1` hit `FTL=EF:06`. Fixed cleanly by patch #3 (`0x4A29E: 76 18 → EB 18`).
2. **Why `BiosStateRollbackPei` (`ROLLBACK_MAX_FAILS = 3`) tripped on `606A0` DDR4/UPI changes:**
   - A DDR4/UPI frequency change on `606A0` legitimately performs 2 internal warm resets (3 PEI passes), triggering `Counter >= 3` before Pass 3 completes training.
3. **Never sweep unknown PCU B2P opcodes with `data=0`:**
   - Early `QstmProbePei v1` swept unknown opcodes `0x8F`, `0x9E`, `0xAA`, which are PCU write commands in `UncoreInitPeim`, hanging Pass 3 at POST `0xA9`. `v2` uses strictly read-only B2P `CMD 5`.

---

## 3. Verified Live Measurements (Combined Unlocks Active)

### 3.1 Combined BIOS Settings (`25/25 OK` via `lab:bios set`)

- **Memory:** `SocketMemoryConfig`: `0x16e=2` (Enforce POR=Disabled), `0xb9=0` (Fast Boot=Disabled), `0xd1=1` (XMP Custom), `0xe3=18` (`DDR4-3000`), `0xe0=1` (`1N`), `0xd2=22, 0xd3=22, 0xd4=22, 0xd5=52` (`22-22-22-52`).
- **UPI & Prefetchers:** `SocketMpLinkConfig`: `0xf=2` (`11.2 GT/s`), `0x1c=1` (XPT), `0x1d=1` (KTI), `0x1e=1` (XPT Remote), `0x1f=0` (RdCur), `0x25=1` (Stale AtoS).
- **Power / Turbo / C-States:** `SocketPowerManagementConfig`: `0x3a=1` (MWAIT), `0x35=1` (C6), `0x7=1` (Dyn SST-PP), `0x9=0` (cTDP Lock=0), `0x1ad=0` (RAPL Lock=0), `0x4f=1` (EET=Off), `0x10=1` (APS rocketing), `0x5=0` (GPSS=0), `0xf=0` (EPP=Perf), `0x51=1` (BIOS EPB), `0x52=0` (EPB=Perf).

### 3.2 Hardware Verification Results

- **IMC Timings (`lab:timings`):** `DDR4-3000 (1500 MHz, tCK=0.6667 ns, ratio=30×100)`, `22-22/22-22-52 CR=1N`, `tRC=71`, `tCWL=20`, **`0` CE / `0` UE** across `mc0..mc7`.
- **UPI Hardware Speed (`setpci` + `perf stat`):**
  - `7e:02.0`, `7e:03.0`, `fe:02.0`, `fe:03.0` offset `+0xD4 = 0x00000006` (`(val & 7) - 4 = 2` → **`11.2 GT/s`**).
  - `perf stat -a --per-socket -e uncore_upi_0/event=0x01/,uncore_upi_1/event=0x01/ -- sleep 1`:
    - S0 `uncore_upi_0/1`: **`1,404 MHz` (`1.400 GHz kfclk × 8 = 11.20 GT/s`)**
    - S1 `uncore_upi_0/1`: **`1,404 MHz` (`1.400 GHz kfclk × 8 = 11.20 GT/s`)**
- **Memory & Cross-Socket UPI Bandwidth / Latency (1-channel DDR4-3000 on S0, remote access from S1 across 2× 11.2 GT/s UPI):**
  - Local (S0 → S0 DDR4-3000): **`111.09 ns`** random pointer-chase, **`14.17 GB/s`** 6T AVX-512 read.
  - Remote (S1 → UPI 11.2 → S0 DDR4-3000): **`192.46 ns`** random pointer-chase, **`9.02 GB/s`** 6T AVX-512 read, **`0` ECC / `0` MCE**.
- **NorthPeak Trace Hub & Debug MSRs:**
  - `cpu0/1 0xC80 = 0x00000000c0000001` (`ENABLE=1, LOCK=1, DEBUG_OCCURRED=1`).
  - `00:02.4` and `80:02.4` bound to `intel_th_pci`, exposing `0-dcih`, `0-gth`, `0-lpp`, `0-msc0`, `0-msc1`, `0-rtit`, `0-sth`.
  - `MSR 0x64B = 0x00000000` (unlocked), `MSR 0x610 = 0x0015863000158528` (RAPL unlocked).

### 3.3 FIVR Undervolt Sweep (Core Domain 0 + Mesh Domain 2, 6C Heavy AVX-512 FMA on S0)

| Offset (Core & Mesh) | 1C Scalar (`MSR 0x198`) | 6C AVX-512 FMA (`25x`) | S0 Package Power | Temp (`TjMax=105 °C`) | Result |
|----------------------|-------------------------|------------------------|------------------|-----------------------|--------|
| `0 mV` (stock) | `30x` | `0.9700 V` | `87.5 W` | `53 °C` | Pass |
| `-100 mV` | `30x` | `0.8724 V` | `77.2 W` | `51 °C` | Pass |
| `-120 mV` | `30x` | `0.8500 V` | `76.3 W` | `51 °C` | Pass (both S0 & S1 verified!) |
| `-140 mV` | `30x` | `0.8324 V` | `73.6 W` | `51 °C` | Pass (S0) |
| `-160 mV` | `30x` | `0.8124 V` | `71.5 W` | `51 °C` | Pass (S0) |
| `-180 mV` | `30x @ 0.8774 V` | `0.7925 V` | `68.8 W` | `51 °C` | Pass on S0; **S1 froze** (binning variance) |
| `-200 mV` | `30x` | `0.7725 V` | `68.4 W` | — | Pass (S0) |
| `-220 mV` | `29x @ 0.8199 V` | `0.7549 V` | `66.3 W` (`-24.2%`) | — | Pass (S0, `0` MCE) |

Because `MSR 0x150` Domain 0 is independently programmable per core (and per socket),
production/daily undervolting on this 2P `QSTM` pair should use **`-120 mV`** uniformly
(or per-socket asymmetric offsets such as S0 `-160 mV` / S1 `-120 mV`).

---

## 4. Raw Silicon ROM Microcode (`uCode 0x00`) Experiment

To test whether `uCode 0x1F` (2019-07-22) enforces any hidden software locks or disables
pre-production features on `QSTM`, we invalidated the `606A0` FIT microcode blob and dumped
early PEI state over `COM1` via a standalone IA32 PEIM (`NoUcodeDumpPei`):

1. **FIT hardware microcode loader quirk:** Patching only the outer 48-byte Intel microcode
   header signature (`+0x0C`: `0x000606A0 → 0x000606AF`, with checksum adjusted) still loaded
   `uCode 0x1F` cleanly — the Ice Lake-SP hardware FIT loader matches the **inner signed header
   at `+0x54`** (`0x1B000E4`). Invalidating **both** `+0x0C` and `+0x54` forced true raw ROM
   silicon (`MSR 0x8B = 0x0000000000000000`).
2. **2P KTI failure without microcode (`FTL=D8:02`):** On true `uCode 0x00`, Socket 0 (SBSP)
   executes SEC and Early PEI normally, but KTI `sub_FFD04F2E` (`0xA3:01`) times out after 5 s
   waiting for Socket 1 (PBSP) `BootGo` check-in (`CSR 0x13220040 & 0xFF00 == 0x0200`) and
   halts with **`FTL=D8:02`**.
3. **Raw `uCode 0x00` vs. `uCode 0x1F` telemetry diff (Socket 0 in PEI):**
   - **Identical (hard-wired in silicon fuses, NOT added by `uCode 0x1F`):**
     - `MSR 0xCE = 0x8008082FFB811600`, `MSR 0x194 = 0` (`OC_BINS = 0`),
     - `MSR 0x1AD = 0x1B1B1B1B1B1B1C1E` (`30x/28x/27x`), `MSR 0x1AE = 0x100E0C0A08060402`,
     - `MSR 0x10A = 0x0B` (`IA32_ARCH_CAPABILITIES`), `MSR 0xC80 = 0x80000000` (unlocked in PEI).
   - **Different (requires `uCode 0x1F` PCode payload):**
     - `PCU_MISC_CONFIG` (B2P `CMD 5`) reads `0x00000000` (vs. `0x00000002` with `0x1F`),
     - `MSR 0x150` OC Mailbox (`cmd 0x01`/`0x11`) and `MSR 0x621` (`UNCORE_RATIO_LIMIT_STATUS`)
       all return `0x0000000000000000` on `uCode 0x00`, showing that full PCU PCode + 2P UPI
       bring-up depend on the `0x1F` microcode update.
   - **Raw `CPUID(7, 0)` on `QSTM` (`uCode 0x00`):** `EBX = 0xF3BFBFFF` (`SGX`, `HLE`, `RTM`,
     `Intel PT`), `ECX = 0x40417F4E` (`TME`, `LA57`, `SGX_LC`), `EDX = 0xBC040012` (includes
     undocumented ES1 `EDX[1] = 1`).

---

## 5. BCLK / SMBus / `PID_ICC`, Hardware `TME` / `MK-TME`, `SGX`, `Intel PT` & `MSR 0x64B` Audit

1. **BCLK / SMBus / PCH `PID_ICC` (`0xDC`) Confirmation:**
   - Full `i2c-0` scan including all 8 channels (`0x01..0x80`) of the `0x70` (`PCA9548`) I2C mux confirmed **zero external clock generator** on IMB760 (only `0x22` GPIO expander on mux ch0, `0x28`/`0x2f` `nct7802`, `0x44` RTC/BMC notify, `0x48` sensor).
   - `PID_ICC` (`0xFDDC0000`) exposes only 8 host-readable `CLKREQ` / clock buffer registers (`+0x100, +0x104, +0x1000, +0x1004, +0x1008, +0x1024, +0x1028, +0x1038`); all PLL/divider registers remain hardware-locked by `CSE_INTEL_SAI`. Note: blindly scanning unmapped P2SB ports `0x80..0xFF` via `/dev/mem` hangs the C621A sideband fabric (recoverable via IPMI DC cycle).
   - Setting `PchSetup:0x3f6 = 255` (`Pcie Pll SSC = Disable`) reaches the absolute software BCLK ceiling (`100.000 MHz`, `tsc: Detected 2200.000 MHz`).
2. **Hardware `TME` + `MK-TME` (63 KeyIDs) Activated Live on `QSTM` (`606A0` R0 ES1):**
   - Setting `SocketProcessorCoreConfig:0x2a = 1` (`TME`) and `0x2c = 1` (`TME-MT`) alongside `Limit CPU PA to 46 bits = Disable` booted cleanly on the first try with `DDR4-3000 + UPI 11.2 GT/s + 0xC80 + C6`:
     - `dmesg`: `x86/tme: enabled by BIOS`, `x86/mktme: enabled by BIOS`, **`x86/mktme: 63 KeyIDs available`**.
     - `MSR 0x981 (TME_CAPABILITY) = 0x000003f600000001` (`AES-XTS-128`, 6 KeyID bits), `MSR 0x982 (TME_ACTIVATE) = 0x000100060000000b` on both sockets.
     - **Measured AES-XTS-128 inline memory cost (1-channel `DDR4-3000` + `UPI 11.2 GT/s`, `0` ECC errors):**
       - Local S0: `111.09 ns → 125.95 ns` (`+14.86 ns`), 6T read `14.17 GB/s → 10.16 GB/s` (`-28.3%`).
       - Remote S1 via UPI: `192.46 ns → 209.72 ns` (`+17.26 ns`), 6T read `9.02 GB/s → 7.59 GB/s` (`-15.9%`).
   - **Intel SGX (`0x97 = 1, 0x46 = 1`):** Remained disabled by BIOS (`MSR 0x3A = 0x100005`, `PRMRR = 0`) because Socket 1 is currently memoryless (`Initmem setup node 1 as memoryless`; 2P SGX requires populated DIMMs on both sockets).
3. **`Intel PT`, `MSR 0x64B` (`cTDP`), & `MSR 0x150` OC Mailbox Audit:**
   - **Intel PT (`perf record -e intel_pt//u`)** captures live hardware branch traces out of the box on `QSTM`, and NorthPeak `0-gth` (`00:02.4` / `80:02.4`) is bound under `intel_th_pci` (`intel_th_msu`/`intel_th_sth` sub-modules are simply not shipped in the default Ubuntu kernel package).
   - **Unlocked `MSR 0x64B` (`cTDP Control`)** accepts writes `0 / 1 / 2` cleanly in Linux, while `0x649`/`0x64A` represent lower base bins (`21x` / `19x` vs. `22x` nominal) and leave `MSR 0x1AD` (`0x1b1b1b1b1b1b1c1e`) unchanged.
   - **`MSR 0x150` read audit:** `GET_AVX_OFFSET (0x1A) = 0x00000000` (zero stock AVX negative offset), `GET_MIN_MAX_RATIO (0x1C) = 0x00031e1e`, `GET_SVID_CFG (0x12) = 0`, `GET_FIVR_CFG (0x14) = 0`, `GET_ICCMAX (0x16)` and `GET_VR_TOPOLOGY (0x04)` return `st = 0x1f` (unsupported).


