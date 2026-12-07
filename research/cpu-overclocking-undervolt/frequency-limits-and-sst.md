# Frequency Ceiling Audit, Pre-EOP ME/SPS ICC, P2SB & Intel SST-TF/PP/BF

Exhaustive hardware and firmware investigation of every potential method to exceed fused frequency ceilings or sustain peak clocks on more active cores on **Axiomtek IMB760 (C621A PCH, SPS `4.4.3.263`) + Dual Intel Ice Lake-SP ES `606A5`** (2×36C / 144T, microcode `0x0c0002f0`).

Back to overview: [`README.md`](README.md).

---

## 1. Verdict (TL;DR)

1. **Software frequency ceilings are silicon- and ME-enforced**:
   - **BCLK**: hard-clamped to **`100.000 MHz`** (`min = max = 100,000,000 Hz`, downspread-only SSC) inside Intel SPS `4.4.3.263` ICC (`IccHwSku = 0x00000000`) and SAI-locked inside PCH `PID_ICC (0xDC)`. Disabling SSC (`PchSetup:0x3f6=255`) already reaches the absolute software BCLK ceiling (`100.000 MHz`).
   - **Core / Mesh / AVX multipliers**: `OC_BINS = 0` (`MSR 0x194`) and `CAPID4[28] = 0` (`7f:1e.3 +0x94`). `MSR 0x1AD`, `MSR 0x1AE`, and `MSR 0x150` `cmd 0x1B` accept writes only downward; P-unit clamps all upward overrides to the fused turbo curve (`36x` ≤18C/socket, `30x/28x/26x` all-core SSE/AVX2/AVX-512, `24x` Mesh).
2. **Real, live-verified ways to hold peak clocks on more active cores**:
   - **Intel SST-TF (Turbo Frequency) + SST-CP (Core Power)**: fully supported and unlocked at runtime via `intel-speed-select` (`/dev/isst_interface` + `isst_if_mmio`). Even with **all 72 physical cores 100% loaded**, SST-TF holds **16 HP cores (8+8) at `3600 MHz` (+600 MHz / +20%)**, **32 HP cores (16+16) at `3500 MHz` (+500 MHz)**, or **48 HP cores (24+24) at `3200 MHz` (+200 MHz)** while the remaining LP cores stay active at `2200 / 2100 / 1500 MHz`.
   - **Intel SST-PP Level 3 (live dynamic toggle, 32C/socket = 64C)**: **unlocked at runtime** (`get-lock-status:unlocked` with `SocketPowerManagementConfig:0x7=1, 0x9=0`) via `intel-speed-select perf-profile set-config-level -l 3 -o` (zero reboot!). Delivers a **real AVX-512 SST-TF boost** (`HP=16`: **`+300 MHz` HP / `+200 MHz` LP**, **`+11.2%` HP GFLOP/s** and **`+2.8%` higher total socket throughput even with 4 fewer cores**; `HP=8`: `+200 MHz` HP/LP, `+6.3%` HP / `+0.6%` total). Not beneficial for standard all-core throughput (`-7.7..-14.0%` total due to 4 fewer cores) or INT/AVX2 SST-TF (PCode clamps `HP=16 AVX2` from advertised `3300 MHz` down to `3200 MHz`). Do **not** set statically via BIOS (`0x7=0, 0x6=3`), which hangs IMB760 PEI at POST `0xee`.
   - **Intel SST-BF (`base-freq`)**: supported at runtime (`enable:success`), raising guaranteed base on 16 HP cores/socket to `2500 MHz` and raising `TjMax` from `106 °C` to `110 °C`.

---

## 2. Intel SST Capabilities & Live Measurements (`606A5` ES)

### 2.1 Live `intel-speed-select` Feature Matrix

Verified via `/usr/lib/linux-tools-6.8.0-142/intel-speed-select`:
- `SST-PP` (`perf-profile`): **supported & unlocked at runtime** (`get-lock-status:unlocked` when `SocketPowerManagementConfig:0x7=1` and `0x9=0`), **3 fused profiles** (`Level 0 = 36C/270W`, `Level 3 = 32C/250W`, `Level 4 = 32C/205W`). Live switching via `intel-speed-select perf-profile set-config-level -l 3 -o` (and back via `-l 0 -o`) works in <1 s with zero reboot, dynamically offlining/onlining 4 physical cores (8 threads) per socket (`3, 20, 26, 28` on S0; `39, 56, 62, 64` on S1) and immediately updating `MSR 0x1AD` (`0x1e1e1f2021232324` ↔ `0x1d1d1d1d1e202124`).
  > [!WARNING]
  > **Do not select SST-PP Level 3 statically in BIOS** (`SocketPowerManagementConfig:0x7=0, 0x6=3`): on IMB760 V1.00, static core-count reduction in PEI triggers an internal cold reset (`0xb1 0xaf 0xaf`) and then reproducibly hangs at POST `0xee` (skipping `0xe6` before `DxeIpl 0x4f`). Furthermore, a sticky PCU state causes even DC IPMI resets and `BiosStateRollbackPei` (`0xe2`) to keep hanging at `0xee` until a **full AC (G3) power cycle** (`lab:power cycle`). Always use dynamic runtime switching (`0x7=1, 0x9=0`) instead.
- `SST-TF` (`turbo-freq`): **supported & unlocked at runtime** (`0x7f/0x01 = 0x00000003`, enabled via `0x7f/0x02` bit 17).
- `SST-CP` (`core-power`): **supported & unlocked at runtime** via PCU MMIO (`isst_if_mmio`: `+0x04` `PM_QOS_CONFIG`, `+0x08..0x14` `PM_CLOS[0..3]`, `+0x20 + 4*(phy_id>>1)` `PQR_ASSOC` with CLOS ID in bits `[17:16]`).
- `SST-BF` (`base-freq`): **supported & unlocked at runtime** on Level 0 (`16 HP cores/socket`, `P1_hi = 2500 MHz`, `P1_lo = 1900 MHz`, `TjMax = 110 °C`).

### 2.2 Fused Profile Comparison: Level 0 (`36C`) vs Level 3 (`32C`)

| Metric (per socket) | Level 0 (`Base`, 36C / 72C total) | Level 3 (`Config 3`, 32C / 64C total) | Delta (L3 vs L0) |
| --- | ---: | ---: | --- |
| TDP / TjMax | `270 W` / `106 °C` | `250 W` / `105 °C` | `-20 W` / `-1 °C` |
| Base (`P1`) SSE / AVX2 / AVX-512 | `2200 / 2100 / 1500 MHz` | `2300 / 2100 / 1700 MHz` | **`+100 / 0 / +200 MHz`** |
| All-core Turbo SSE / AVX2 / AVX-512 | `3000 / 2800 / 2600 MHz` | `2900 / 2900 / 2600 MHz` | `-100 / +100 / 0 MHz` |
| ≤18C Turbo SSE / AVX2 / AVX-512 | `3600 / 3400 / 3400 MHz` | `3600 / 3400 / 3400 MHz` | `0` |
| **SST-TF 8 HP** SSE / AVX2 / AVX-512 | `3600 / 3400 / 3200 MHz` | `3600 / 3400 / 3400 MHz` | **`0 / 0 / +200 MHz`** |
| **SST-TF 16 HP** SSE / AVX2 / AVX-512 | `3500 / 3200 / 2700 MHz` | `3200 / 3300 / 3000 MHz` | **`-300 / +100 / +300 MHz`** |
| **SST-TF 24 HP** SSE / AVX2 / AVX-512 | `3200 / 3000 / 2500 MHz` | `3000 / 3000 / 2700 MHz` | **`-200 / 0 / +200 MHz`** |
| **SST-TF LP clip** SSE / AVX2 / AVX-512 | `2200 / 2100 / 1500 MHz` | `2300 / 2100 / 1700 MHz` | **`+100 / 0 / +200 MHz`** |

### 2.3 Live SST-TF Verification (Level 0, `-85 mV` FIVR UV, `EPP=performance`)

Measured via `APERF/MPERF` with **100% saturation across all physical cores** (36T on Socket 0, and 72T dual-socket):

| Workload & Active Cores | Config | HP Cores Measured | LP Cores Measured | Gain vs All-Core Stock |
| --- | --- | ---: | ---: | --- |
| **36T INT (Socket 0)** | Stock (SST-TF Off) | `2999.8 MHz` (all 36) | — | baseline |
| **36T INT (Socket 0)** | SST-TF `8 HP / 28 LP` | **`3600.5 MHz`** | `2200.1 MHz` | **`+600.7 MHz` (+20.0%)** |
| **36T INT (Socket 0)** | SST-TF `16 HP / 20 LP` | **`3500.4 MHz`** | `2200.1 MHz` | **`+500.6 MHz` (+16.7%)** |
| **36T INT (Socket 0)** | SST-TF `24 HP / 12 LP` | **`3200.1 MHz`** | `2147.3 MHz` | **`+200.3 MHz` (+6.7%)** |
| **72T INT (Dual-Socket)** | SST-TF `16 HP (8+8) / 56 LP` | **`3600.3 MHz`** | `2200.1 MHz` | **`+600.3 MHz` (+20.0%)** |
| **36T AVX-512 L1 (Socket 0)** | Stock (SST-TF Off) | `2799.0 MHz` (all 36) | — | baseline |
| **36T AVX-512 L1 (Socket 0)** | SST-TF `8 HP / 28 LP` | **`3399.8 MHz`** | `2100.1 MHz` | **`+600.8 MHz` (+21.5%)** |
| **36T AVX-512 L1 (Socket 0)** | SST-TF `16 HP / 20 LP` | **`3199.7 MHz`** | `2099.9 MHz` | **`+400.7 MHz` (+14.3%)** |
| **36T AVX-512 L1 (Socket 0)** | SST-TF `24 HP / 12 LP` | **`2998.8 MHz`** | `2099.2 MHz` | **`+199.8 MHz` (+7.1%)** |

### 2.3b Live A/B Benchmark: SST-PP Level 0 (`36C`) vs Dynamic Level 3 (`32C`)

Measured apples-to-apples on Socket 0 in the same boot (`-85 mV` Core/Mesh UV, Fixed `2.4 GHz` Mesh `0x1818`, `EPP=performance`) using identical 8-accumulator non-zero INT / AVX2 (License L1) / AVX-512 (License L2) FMA kernels, switching live via `intel-speed-select perf-profile set-config-level -l {3|0} -o`:

| Workload (Socket 0) | Level 0 (`36C`) Freq | Level 3 (`32C`) Freq | Freq Delta | Level 0 Throughput | Level 3 Throughput | Throughput Delta | S0 Power (L0 → L3) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| **All-Core INT** (`36C` vs `32C`) | `2998 MHz` | `2898 MHz` | `-100 MHz` | `367.3 Gops/s` | `315.8 Gops/s` | `-14.0%` | `224.4 → 200.7 W` |
| **All-Core AVX2** (`36C` vs `32C`) | `2798 MHz` | `2898 MHz` | `+100 MHz` | `1473.4 GFLOP/s` | `1356.6 GFLOP/s` | `-7.9%` | `225.7 → 216.4 W` |
| **All-Core AVX-512** (`36C` vs `32C`) | `2598 MHz` | `2698 MHz` | `+100 MHz` | `2735.3 GFLOP/s` | `2525.6 GFLOP/s` | `-7.7%` | `250.2 → 241.3 W` |
| **18C INT / AVX2 / AVX-512** | `3577 / 3388 / 3351` | `3566 / 3379 / 3350` | `~0 MHz` | `219.5 / 893 / 1767` | `218.9 / 891 / 1766` | `0%` | `~202 / 200 / 233 W` |
| **SST-TF `HP=8` INT** | `3597 / 2198 MHz` | `3597 / 2298 MHz` | `0 / +100` | `98.0 HP / 307.6 Tot` | `98.1 HP / 285.8 Tot` | `0% HP / -7.1% Tot` | `197.8 → 194.2 W` |
| **SST-TF `HP=8` AVX2** | `3397 / 2098 MHz` | `3396 / 2099 MHz` | `0 / 0` | `397.7 HP / 1256.9 Tot` | `397.6 HP / 1134.2 Tot` | `0% HP / -9.8% Tot` | `202.7 → 193.4 W` |
| **SST-TF `HP=8` AVX-512** | `3197 / 1499 MHz` | **`3397 / 1699 MHz`** | **`+200 / +200`** | `748.2 HP / 1974.8 Tot` | **`795.1 HP / 1987.1 Tot`** | **`+6.3% HP / +0.6% Tot`** | `203.1 → 210.3 W` |
| **SST-TF `HP=16` INT** | `3497 / 2197 MHz` | `3198 / 2254 MHz` | `-300 / +57` | `190.6 HP / 340.2 Tot` | `174.3 HP / 297.2 Tot` | `-8.6% HP / -12.6% Tot` | `223.6 → 199.5 W` |
| **SST-TF `HP=16` AVX2** | `3197 / 2098 MHz` | `3197 / 2098 MHz` | `0 / 0` *(clamped)* | `748.3 HP / 1362.1 Tot` | `748.6 HP / 1239.8 Tot` | `0% HP / -9.0% Tot` | `217.7 → 208.4 W` |
| **SST-TF `HP=16` AVX-512** | `2697 / 1499 MHz` | **`2997 / 1699 MHz`** | **`+300 / +200`** | `1262.0 HP / 2138.2 Tot` | **`1403.2 HP / 2198.2 Tot`** | **`+11.2% HP / +2.8% Tot`** | `209.1 → 226.5 W` |
| **SST-TF `HP=24` INT** | `3197 / 2097 MHz` | `2998 / 2017 MHz` | `-200 / -80` | `261.2 HP / 346.9 Tot` | `245.1 HP / 300.0 Tot` | `-6.2% HP / -13.5% Tot` | `223.8 → 198.2 W` |
| **SST-TF `HP=24` AVX2** | `2997 / 2097 MHz` | `2997 / 2098 MHz` | `0 / 0` | `1052.2 HP / 1420.4 Tot` | `1052.5 HP / 1298.0 Tot` | `0% HP / -8.6% Tot` | `221.6 → 212.7 W` |
| **SST-TF `HP=24` AVX-512** | `2597 / 1499 MHz` | **`2698 / 1699 MHz`** | **`+100 / +200`** | `1823.4 HP / 2349.3 Tot` | **`1894.8 HP / 2292.2 Tot`** | **`+3.9% HP / -2.4% Tot`** | `224.7 → 226.3 W` |

**Key empirical findings:**
1. **Only SST-TF + AVX-512 gets a genuine boost from Level 3**: `HP=16 AVX-512` jumps **`+300 MHz` (`2697 → 2997 MHz`, `+11.2%` HP GFLOP/s)** and **`+200 MHz` on LP (`1499 → 1699 MHz`)**, producing **`+2.8%` higher total socket throughput (`2198 vs 2138 GFLOP/s`) even with 4 fewer cores**. `HP=8 AVX-512` gains `+200 MHz` on both HP (`3197 → 3397 MHz`) and LP (`1499 → 1699 MHz`).
2. **Hidden PCode AVX2 clamp**: although the fused ISST Level 3 table advertises `HP=16 AVX2 = 3300 MHz` (above `HP=16 SSE = 3200 MHz`), PCode clamps AVX2 to `min(SSE, AVX2) = 3200 MHz` — yielding zero SST-TF gain on AVX2.
3. **All-core throughput stays best on Level 0 (`36C`) + SST-TF Off** (`2735 GFLOP/s` AVX-512, `1473 GFLOP/s` AVX2, `367 Gops/s` INT). Level 3 is a clean zero-reboot runtime toggle specifically for mixed **latency-sensitive AVX-512 (8–16 HP cores/socket) + background load**.

### 2.4 HWP Capping vs C6 Active-Core Counting (Live Proof)

Testing `18 busy cores + 6 cores capped to 800 MHz via MSR 0x774 (min=8x, max=8x)` on Socket 0 produced **`3472.7 MHz`** on the 18 busy cores (dropping into the 24-core `35x` bin). Any core in `C0/C1` counts toward P-unit's active-core turbo bucket regardless of its frequency; only **`CC6` sleep** or **`SST-TF`** prevents background cores from dragging down the turbo bin.

### 2.5 On-Demand SST-TF Enable Snippet (Dual-Socket `8+8` HP @ `3.60 GHz`)

```bash
ISS=/usr/lib/linux-tools-6.8.0-142/intel-speed-select
sudo $ISS -c 0,36 core-power enable --priority 1
sudo $ISS -c 0,36 core-power config --clos 0 --min 0 --max 3600
sudo $ISS -c 0,36 core-power config --clos 3 --min 0 --max 3600
sudo $ISS -c 0,36 turbo-freq enable -a
# Assign 8 physical cores + HT siblings per socket to CLOS 0 (HP), rest to CLOS 3 (LP)
sudo $ISS -c 0-7,72-79,36-43,108-115 core-power assoc --clos 0
sudo $ISS -c 8-35,80-107,44-71,116-143 core-power assoc --clos 3
```

To revert:
```bash
ISS=/usr/lib/linux-tools-6.8.0-142/intel-speed-select
sudo $ISS -c 0,36 turbo-freq disable -a
sudo $ISS -c 0-143 core-power assoc --clos 0
sudo $ISS -c 0,36 core-power disable
```

---

## 3. Hard Walls Confirmed (BCLK, PCH ICC, P2SB, MSRs, OC Mailbox, B2P)

### 3.1 Pre-EOP Intel ME / SPS `4.4.3.263` ICC Audit (`HECI1` `00:16.0`)

- IDA Pro on `SiInitPreMem` (`sub_FFC24E0E`, `sub_FFC24ECC`, `sub_FFC24FBE`), `HeciInitDxe` (`sub_C98`, `sub_1584`), and `SpsDxe` (`sub_CBC`) showed:
  - Both `HeciInitDxe` and `SpsDxe` gate `END_OF_POST` (`MKHI 0x0CFF`) on `MeRcConfiguration:0x4` (`GUID 2B26358D-F899-41C4-9BC2-82A338B993D8`, `2 = Enable`, `0 = Disable`).
  - Linux `mei_me` refuses to bind to SPS (`OperationMode = 0x0f`), leaving `00:16.0` BAR0 (`H_CB_WW`, `H_CSR`, `ME_CB_RW`, `ME_CSR_HA`) directly accessible using strict 32-bit MMIO transactions (`ctypes.c_uint32`).
- After normal boot (`END_OF_POST` sent), HECI1 client `8` (ICC, API `0x00040000`) responds with `0x0B` (`ICC_STATUS_CMD_NOT_SUPPORTED_AFTER_END_OF_POST`) to `0x18` and `0x1A`.
- Temporarily setting `MeRcConfiguration:0x4 = 0` via a one-shot UEFI Shell app (no BIOS flash; cleanly restored to `2` afterward) opened full pre-EOP ICC access from Linux and established:
  - **Implemented ICC commands in SPS `4.4.3.263`**: only `0x14` (`GET_CLOCK_CAPABILITIES`), `0x18`/`0x19` (ModPHY HSIO table, 2848 B), and `0x1A`/`0x1B` (`GET/SET_CLOCK_SETTINGS`). No `GET/SET_PROFILE` commands exist despite default `UserProfile0..4` (`OverClocking`) template records in ME `MFS`.
  - **`cmd 0x14` (`GET_CLOCK_CAPABILITIES`)**: `Version = 19`, `FW = 4.4.3.263`, **`IccHwSku = 0x00000000`** (non-OC server PCH).
  - **`cmd 0x1A` (`GET_CLOCK_SETTINGS`)**: only `ReqClock = 1` is valid (`clk = 0, 2..7` return `0x0501`):
    - `ClockingMode = 0x10` (`InternalAlternate`)
    - `Freq = 100,000,000 Hz`, `UserFreq = 100,000,000 Hz`
    - **`MinFreq = 100,000,000 Hz`, `MaxFreq = 100,000,000 Hz`**
    - `SscMode = 2` (downspread), `SscPercent = 0` (with `PchSetup:0x3f6=255`), `MaxSscPercent = 50` (`0.50%`).
  - **`cmd 0x1B` (`SET_CLOCK_SETTINGS`, `ReqClock = 1`)**: passing `100.5 MHz`, `101.0 MHz`, or `99.5 MHz`, sweeping `flags = 0x00..0x80`, or requesting upspread (`ssc_m = 0`) / center (`ssc_m = 1`) returns `status = 0x0000` while clamping frequency back to `100,000,000 Hz` and `ssc_m = 2`. Only `flags[0]` toggles `-0.47%` downspread (`ssc_p = 47` ↔ `0`).

### 3.2 PCH P2SB (`00:1f.1`) & `PID_ICC` (`0xDC`) Audit

- Enabling `PchSetup:0x406=1` (`Reveal PCH P2SB device`) and `PchSetup:0x407=1` (`Unlock PCH P2SB`) exposes `00:1f.1` (`8086:a1a0`, 16 MiB `SBREG_BAR`).
- Scanning `PID_ICC (0xDC)` offsets `0x0000..0x4000` via P2SB SBI `CR_RD` (`opcode 0x06`) returned only **8 host-readable registers** (`0x0100, 0x0104, 0x1000, 0x1004, 0x1008, 0x1024, 0x1028, 0x1038` — `CLKREQ`/clock buffer masks). All PCH BCLK PLL / divider registers are hardware SAI-locked to ME/SPS.
- > [!WARNING]
  > **Do not leave `PchSetup:0x406=1` enabled in production**: when P2SB is visible, Linux PCI reassigns `00:1f.1` BAR0 from `0xFD000000` to `0x200000000000`. Any subsequent UEFI runtime `SetVariable` (`efibootmgr`, `lab:bios set`) enters AMI SMM, which accesses hardcoded `0xFD000000` and hangs the host until BAR0 is manually restored (`setpci -s 00:1f.1 14.l=00000000 10.l=fd000004`).

### 3.3 CPU Ratio MSRs, OC Mailbox & B2P Audit

| Interface | Live / IDA Pro Result |
| --- | --- |
| `MSR 0x1AD` (`TURBO_RATIO_LIMIT`) & `MSR 0x1AE` (`TURBO_RATIO_CORES`) | Both writable (`MSR 0xCE[28]=1`), e.g. `0x1AE = 0x2424242424242424` reads back cleanly, but under 20T/24T/36T load P-unit strictly enforces the fused curve (`OC_BINS = 0`, `CAPID4[28] = 0`). |
| `MSR 0x150` `cmd 0x02` / `0x03` | `0x02` (`p1=0..8`) reads fused per-active-core ratios (`36..30x`); `0x03` (write) returns `rc = 0x1f`. |
| `MSR 0x150` `cmd 0x11` ratio bits `[7:0]` | Writing `38x` (Domain 0) or `26x` (Domain 2) returns `rc = 0x05` (fused clamp). |
| `MSR 0x150` `cmd 0x1A` / `0x1B` (AVX offset) | Writable (`rc = 0x00`), but strictly subtractive under live 18T AVX-512 load (`0x000` = `3381 MHz`, `0x420` = `3281 MHz`, `0x440` = `3182 MHz`). |
| `MSR 0x150` `cmd 0x1C` / `0x1D` | `0x1C` returns `0x00082424` (`Pn=8x`, `P0=36x`); `0x1D` returns `rc = 0x1f`. |
| `PpmInitializeDxe` / `PpmInitializePei` / `UncoreInitPeim` B2P | Complete IDA Pro audit found zero hidden B2P commands capable of raising Core/Mesh/BCLK above fused limits; `FLEX_RATIO` (`MSR 0x194`) can only lower non-turbo `P1` (`≤22x`). |
| Microcode (`0x0C0002B0` vs `0x0C0002F0`) | `OC_BINS`, `CAPID4[28]`, and the turbo ratio curve are hardware e-fuses on `606A5`. Stripping microcode on ES stepping `606A5` risks no-POST without any Haswell-EP-style pcode bypass. |
