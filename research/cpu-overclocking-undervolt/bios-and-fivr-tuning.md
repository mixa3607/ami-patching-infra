# BIOS Reverse Engineering & FIVR Undervolt Characterization

Detailed technical record of the IDA Pro BIOS audit, verified NVRAM profile, fixed Mesh tests, unlocked RAPL vs `VR_TDC` findings, and `MSR 0x150` undervolt sweep on Axiomtek IMB760 with Dual Ice Lake-SP ES `606A5`.

Back to overview: [`README.md`](README.md).

## 1. Live CPU Fuse & Register Audit (Socket 0 & Socket 1 Identical)

| Register / Source | Stock Value | Meaning |
| --- | --- | --- |
| `MSR 0x0CE` (`PLATFORM_INFO`) | `0x8008082ffb811600` | Base=`22x`, Pn=`8x`, **Bit 28 (`PROG_TURBO_RATIO`) = 1**, **Bit 29 (`PROG_TDP_LIMIT`) = 1**, **Bit 30 (`PROG_TJOFFSET`) = 1** |
| `MSR 0x194` (`FLEX_RATIO`) | `0x0000000000000000` | **`OC_LOCK` (bit 20) = 0 (unlocked)**, `OC_BINS` (bits 19:17) = `0` |
| `MSR 0x1AD` (`TURBO_RATIO_LIMIT`) | `0x1e1e1f2021232324` | `36x` (≤18C), `35x` (≤24C), `33x` (≤28C), `32x` (≤30C), `31x` (≤32C), `30x` (34–36C) |
| `MSR 0x1AE` (`TURBO_RATIO_CORES`) | `0x2422201e1c181612` | Active-core thresholds: `18, 22, 24, 28, 30, 32, 34, 36` |
| `MSR 0x150` (`OC_MAILBOX`) | **Unlocked (no `#GP`)** | `GetOcCap(dom=0)=0x0624` (Core: **per-core V-override + V-offset**, max `36x`), `dom=2=0x0618` (Mesh: **V-override + V-offset**, max `24x`), `dom=3=0x0400` (SA/Uncore: **V-offset**); `GET_SVID_CFG (0x12)` & `GET_FIVR_CFG (0x14)` return `rc=0x00`; `GET_VR_TOPOLOGY (0x04)` & `GET_ICCMAX (0x16)` return `rc=0x1f` |
| `MSR 0x601` (`VR_CURRENT_CONFIG`) | `0x0000000000000c70` | `398.0 A`, **bit 31 `LOCK = 0` (unlocked)** |
| `MSR 0x610` (`PKG_POWER_LIMIT`) | `0x00158a2000158870` | `PL1 = 270 W` (1s), `PL2 = 324 W` (1s), **bit 63 `LOCK = 0` (unlocked)** |
| `MSR 0x614` (`PKG_POWER_INFO`) | `0x000f18d003380870` | TDP=`270 W`, Min=`103 W`, Max=`794 W` |
| `MSR 0x620` (`UNCORE_RATIO_LIMIT`) | `0x0000000000000818` | Mesh `8x..24x` (`800..2400 MHz`), unlocked |
| `7f:1e.3 +0x94` (`CAPID4`) | `0x04002cc0` | Bit 28 (`XE/OC` fuse) = `0` |
| `7f:1e.0 +0xe8/ec` (`PKG_RAPL_LIMIT` CSR) | `00158870 / 80158a20` | Stock BIOS sets **bit 31 `LOCK = 1`** via `SocketPowerManagementConfig:0x1ad = 1` |
| `dmesg` TSC calibration (stock) | `2194.843 MHz` | **BCLK = `99.7656 MHz`** (active `-0.5%` downspread SSC) |

## 2. IDA Pro BIOS Audit: Active Knobs vs Dead Legacy VFR

Reverse-engineering `PpmInitializeDxe`, `PpmInitializePei`, `PlatformCpuPolicyDxe`, `PlatformCpuPolicyPei`, `PlatformInitPreMem`, `SiInitPreMem`, `UncoreInitPeim`, `SiCpuInitDxe`, `SiCpuInitPei`, `PeiInterposerToSvidMap`, `PchInitDxe`, `SpsPei`, `Platform`, and `0 Descriptor region` established:

1. **Dead Legacy Menu — `Platform` `FORM 1008..1014` (`IntelSetup:0x147..0x176`, `OverClocking`)**:
   - Exposes `Core Max OC Ratio`, `CLR/Ring`, `Uncore Voltage Offset`, `SVID/FIVR`, `VCCin`, and `Filter Pll` claiming `Uses Mailbox MSR 0x150`.
   - **Zero** CPU/PPM modules in the BIOS emit `MSR 0x150` or read `IntelSetup:0x147..0x176`; `Platform.efi` never sets `IntelSetup:0x147`. It is unreferenced legacy VFR.
2. **BCLK / Clocking Architecture (`0 Descriptor region` + `SiInitPreMem`)**:
   - `PCHSTRP[125]` (`@0x2f4`) = `0x2583e800` (bits `[1:0] == 0`), so `SiInitPreMem` (`PeiGetCurrentClockingMode`, `sub_FFC24ECC` + `sub_FFC238FA`) selects **PCH InternalAlternate** (`ClockingMode = 1`), not external `CK420` (`PchSetup:0x17`).
   - `SiInitPreMem` invokes ME/SPS `icc` via HECI client `8` (API `0x00040000`) only for `cmd 0x1A` (GetClockingMode) and `cmd 0x1B` (SetSpreadSpectrum from `PchSetup:0x3f6`: `255 = Disable`, `254 = Auto`).
   - No standalone clockgen exists on `i2c-0` (see [`vrm-i2c-telemetry.md`](vrm-i2c-telemetry.md)). BCLK overclocking above `100.00 MHz` is unavailable, but disabling SSC (`PchSetup:0x3f6=255`) recovers `+0.24%` (`99.766 → 100.000 MHz`).
3. **Real Active Code Paths (`SocketSetup` → `PpmInitializeDxe`/`Pei` + `UncoreInitPeim`)**:
   - **`SocketPowerManagementConfig:0x3a` (`Enable Monitor MWAIT`) & `0x35` (`CPU C6 report`)**: Both default to `0` (`Disable`) in stock IMB760 BIOS. Without MWAIT+C6, `intel_idle` cannot load (`acpi_idle` only offers `POLL`/`C1`), keeping all 36 cores/socket active (`C0/C1`). That **traps Turbo at the 36-core bin (`3.0 GHz`) even for 1T workloads** and wastes **`~152 W` AC at idle** (`306 W` wall idle).
   - **`SocketPowerManagementConfig:0x1ad` (`Package RAPL Limit CSR Lock`)**: `PpmInitializeDxe` `sub_3F08` / `sub_3B0C` software-clamp `PL1 <= TDP` and `PL2 < 120% TDP` when `CAPID4[28] == 0`, and `sub_21FC` locks PCU CSR `0x040200EC` (`7f:1e.0 +0xec`) unless `0x1ad = 0`. Clearing `0x1ad = 0` leaves both `MSR 0x610` and `7f:1e.0 +0xe8/ec` unlocked in Linux.
   - **`SocketPowerManagementConfig:0x1f..0x2e` (`FORM 897: Overclocking`, `MSR 0x1AD`/`0x1AE`)**: Wired into `PpmInitializeDxe` (`sub_28B4`) and `PpmInitializePei` (`sub_FFC12307`), gated on `MSR 0xCE[28]`. Live testing confirmed `MSR 0x1AD` can lower bins (`26x` works), while upward overrides (`36x` all-core / `40x` 1-core) are clamped in P-unit silicon because `OC_BINS = 0`.
   - **`SocketPowerManagementConfig:0x1` / `0x2` (`Uncore Freq Scaling` / `Uncore Freq`)**: `PlatformCpuPolicyDxe` does not propagate `0x1`/`0x2` into `MSR 0x620` at boot (`0x620` stays `0x0818`). Pinning Mesh to `2.4 GHz` works at runtime via `MSR 0x620 = 0x1818` (`wrmsr`); P-unit clamps ratios `> 24x` back to `24x`.

## 3. Verified BIOS NVRAM Profile (`lab:bios set`)

Applied and verified across cold reboot (`overall=0x0`):

```bash
cd tools/deno && deno task lab:bios set --reboot --wait \
  SocketPowerManagementConfig:0x3a=1 \
  SocketPowerManagementConfig:0x35=1 \
  SocketPowerManagementConfig:0x1ad=0 \
  SocketPowerManagementConfig:0x4f=1 \
  SocketPowerManagementConfig:0x10=1 \
  SocketPowerManagementConfig:0x1=0 \
  SocketPowerManagementConfig:0x2=24 \
  PchSetup:0x3f6=255
```

| VarStore:Offset | Setting | Change | Verified Hardware Effect |
| --- | --- | --- | --- |
| `SocketPowerManagementConfig:0x3a` | `Enable Monitor MWAIT` | `0 → 1` | Loads `intel_idle` (`POLL / C1 / C1E / C6`) |
| `SocketPowerManagementConfig:0x35` | `CPU C6 report` | `0 → 1` | Unlocks `3.1–3.6 GHz` turbo bins (`+20%` ≤18C/socket) & cuts wall idle **306 W → 154 W** |
| `SocketPowerManagementConfig:0x1ad` | `Package RAPL Limit CSR Lock` | `1 → 0` | Unlocks `7f:1e.0`/`ff:1e.0 +0xec` (`00158a20`, bit 31 = `0`) |
| `SocketPowerManagementConfig:0x4f` | `Energy Efficient Turbo` | `0 → 1` | Disables EET (`MSR 0x1FC[19] = 1`) |
| `SocketPowerManagementConfig:0x10` | `APS rocketing` | `0 → 1` | Instant turbo ramp-up in HWP pcode |
| `SocketPowerManagementConfig:0x1` / `0x2` | `Uncore Freq Scaling` / `Freq` | `1→0`, `127→24` | Stored cleanly; runtime `MSR 0x620=0x1818` still needed to pin Mesh |
| `PchSetup:0x3f6` | `Pcie Pll SSC` | `254 → 255` | Exact **`100.000 MHz` BCLK** (`Refined TSC: 2200.000 MHz`, was `2194.843 MHz`) |

## 4. Runtime Measurements: Before vs After BIOS, Fixed Mesh & Unlocked RAPL

### Before vs After BIOS Tuning (`0 mV` stock voltage, `270 W / 324 W` RAPL)

| Workload | Stock BIOS (`MWAIT/C6=Off`, SSC Auto) | Tuned BIOS (`MWAIT/C6=On`, SSC Off) | Delta |
| --- | --- | --- | --- |
| **BCLK / TSC** | `99.766 MHz` (`2194.843 MHz`) | **`100.000 MHz` (`2200.000 MHz`)** | **`+0.24%`** |
| **Idle (CPU P0 / P1 / Wall AC)** | `126.8 / 124.4 W` (`306 W` wall, `45/41 °C`) | **`43.1 / 39.0 W` (`154 W` wall, `35/32 °C`)** | **`-152 W` wall (`-50%`), `-10 °C`** |
| **1T INT (S0)** | `2993.0 MHz` (`156.3 W`) | **`3600.0 MHz` (`80.0 W`)** | **`+20.3%` clock, `-76 W`** |
| **18T INT (S0)** | `2993.0 MHz` (`202.6 W`) | **`3582.1 MHz` (`216.3 W`)** | **`+19.7%` clock** |
| **36T INT (18+18 dual)** | `2993.0 MHz` (`204/198 W`) | **`3580.4 MHz` (`216/205 W`)** | **`+19.6%` clock** |
| **72T INT (2×36 all-core)** | `2993.0 MHz` (`248/241 W`) | **`3000.0 MHz` (`241/240 W`)** | Full `30x`, `-4 °C` |
| **72T AVX2 FMA (2×36)** | `2793.4 MHz` (`255/249 W`) | **`2800.0 MHz` (`252/247 W`)** | Full `28x` |
| **72T AVX-512 FMA (2×36)** | `2576.1 MHz` (Mesh `1800`, `269/269 W`) | `2579.0 MHz` (Mesh `1800`, `271/270 W`) | Still `VR_TDC` / TDP limited at `0 mV` |
| **MLC Idle Latency (seq / rnd)** | `54.8 ns / 67.9 ns` | **`54.1 ns / 66.0 ns`** | **`-0.7 ns / -1.9 ns`** |

### Fixed Mesh 2.4 GHz (`MSR 0x620 = 0x1818`) Idle Overhead

With C6 enabled, pinning Mesh from dynamic `800–2400 MHz` (`0x0818`) to fixed `2400 MHz` (`0x1818`) costs only **`+2.0 W` per socket (`+4.0 W` total)**:
- `0x0818` (`800/800 MHz` idle): `P0 = 41.8 W`, `P1 = 37.3 W` (`35/32 °C`)
- `0x1818` (`2400/2400 MHz` idle): `P0 = 43.8 W`, `P1 = 39.3 W` (`35/33 °C`) — and with `-85 mV` undervolt it drops to **`42.9 / 38.5 W`** (lower than stock dynamic idle).

### Unlocked RAPL Test & `VR_TDC` Discovery

Raising both `MSR 0x610` and unlocked PCU CSR `PACKAGE_RAPL_LIMIT` (`7f:1e.0`/`ff:1e.0 +0xe8/ec`) from `270W/324W` to `320W/360W` and `360W/400W` in 6-second bursts at `0 mV` still saw `72T AVX-512` cap around `~272 W` (`2562 → 2571 MHz`). Subsequent `MSR 0x64F` (`IA32_CORE_PERF_LIMIT_REASONS`) telemetry during load revealed **bit 23 (sticky log of bit 7 = `VR_TDC`, VR Thermal Design Current)** asserting on both sockets (`0x81808100`).

**FIVR undervolting bypasses `VR_TDC` without stressing the VRM** — lowering `72T AVX-512` to `242–251 W` while locking full fused `2600 MHz` Core + `2400 MHz` Mesh.

## 5. FIVR Undervolt Sweep (`MSR 0x150`)

`MSR 0x150` OC Mailbox `cmd 0x11` (Write V/F Offset, signed 11-bit `round(mV * 1.024)` in bits `[31:21]`):
- **Domain 0 (IA Core)** is **per-core** on Ice Lake-SP (must be written to all 72 physical cores `cpu0..71`; individual weak cores can be tuned separately).
- **Domain 2 (Mesh/Ring)** and **Domain 3 (Uncore/SA)** are **per-socket** (`cpu0` and `cpu36`).

### Step-by-Step Sweep (Fixed Mesh `2400 MHz`, `270 W` RAPL)

| Offset (`Core / Mesh`) | `36T 3.6G` (18+18) Vcore & Power | `72T AVX-512` Core / Mesh / Vcore / Power | `72T AVX-512` Score | Result |
| --- | --- | --- | ---: | --- |
| **`0 / 0 mV`** | `1.107 V`, `216.7 / 207.8 W` (`425 W`) | `2538.5 MHz` / `1800` / `0.927 V` / `273.6 / 269.4 W` | `88,171` | Clean (throttled) |
| **`-40 / -40 mV`** | `1.067 V`, `202.4 / 194.9 W` (`397 W`) | **`2600.0 MHz`** / `2200` / `0.885 V` / `273.8 / 271.2 W` | `92,995` (**+5.5%**) | Clean (`0 err / 0 MCE`) |
| **`-60 / -60 mV`** | `1.047 V`, `196.7 / 187.5 W` (`384 W`) | **`2600.0 MHz` / `2400`** / `0.865 V` / `266.1 / 260.0 W` | `93,061` (**+5.5%**) | Clean (`0 err / 0 MCE`) |
| **`-80 / -80 mV`** | `1.027 V`, `190.8 / 182.2 W` (`373 W`) | **`2600.0 MHz` / `2400`** / `0.845 V` / `254.5 / 250.6 W` | `93,024` (**+5.5%**) | Clean (`0 err / 0 MCE`) |
| **`-100 / -100 mV`** | `1.007 V`, `183.6 / 176.0 W` (`360 W`) | **`2600.0 MHz` / `2400`** / `0.825 V` / **`246.2 / 241.9 W`** | `93,050` (**+5.5%**) | Clean (`0 err / 0 MCE`) |
| **`-110 / -110 mV`** | `0.996 V`, `176.8 / 171.4 W` (`348 W`) | **`2600.0 MHz` / `2400`** / `0.820 V` / **`241.4 / 237.9 W`** | `36T AVX-512: 3368 MHz` | Clean (`0 err / 0 MCE`) |
| **`-120 / -120 mV`** | — | — | — | **Hard freeze (cliff)** |

### Multi-Modal Validation Profiles (`0 err / 0 MCE / 0 EDAC CE`, short <60 s VRM-safe sessions)

Both candidate profiles passed full 72-core 3.6 GHz (Batch A + Batch B), `72T INT`, `72T AVX2`, `72T AVX-512`, and `MLC --loaded_latency -X -d0 -R -I -t10`:

| Metric | Stock (`0 mV`, `0x0818`) | **Profile 1 (`-85 / -85 mV`, `0x1818`, Recommended Daily)** | **Profile 2 (`-100 / -80 mV`, `0x1818`, Aggressive)** |
| --- | --- | --- | --- |
| Margin to `-120 mV` cliff | — | **`+35 mV` Core / `+35 mV` Mesh** | `+20 mV` Core / `+40 mV` Mesh |
| Idle (`P0 / P1`) | `43.1 / 39.0 W` (Mesh 800) | **`42.9 / 38.5 W` (Mesh 2400)** | `43.5 / 39.3 W` (Mesh 2400) |
| `36T INT` (`3.58 GHz`) | `216 / 205 W` (`1.087 V`) | **`183 / 178 W` (`1.022 V`, `-60 W`)** | `184 / 177 W` (`1.006 V`) |
| `72T INT` (`3.00 GHz`) | `241 / 240 W` (`0.977 V`) | **`208 / 203 W` (`0.897 V`, `-70 W`, `49/48 °C`)** | `206 / 201 W` (`0.877 V`, `-74 W`) |
| `72T AVX2` (`2.80 GHz`) | `252 / 247 W` (`0.932 V`) | **`221 / 216 W` (`0.855 V`, `-62 W`, `52/52 °C`)** | `219 / 214 W` (`0.837 V`, `-66 W`) |
| `72T AVX-512` | `2579 MHz`, Mesh `1800`, `271/270 W` | **`2600 MHz`, Mesh `2400`, `252/248 W` (`58/57 °C`)** | `2600 MHz`, Mesh `2100`, `249/244 W` (`61/59 °C`) |
| `MLC -R -I -t10` / Latency | `54.1 / 66.0 ns` | **`44,680 MB/s`, `54.1 / 65.9 ns`, `0 ECC / 0 MCE`** | **`44,685 MB/s`, `54.1 / 66.0 ns`, `0 ECC / 0 MCE`** |

> **Why Profile 1 (`-85 / -85 mV`) is the sweet spot**: keeps `+35 mV` margin from the `-120 mV` freeze cliff, holds **Mesh `2400 MHz`** even under full 72-core AVX-512, cuts full-load CPU power by **40–70 W** (significantly lowering VRM current and MOSFET $I^2R$ heat), and makes fixed `2.4 GHz` Mesh completely free at idle.

## 6. On-Demand Runtime Apply Snippet (Manual / Testing Only — Not Auto-Started)

Apply `-85 mV` Core + `-85 mV` Mesh + fixed `2.4 GHz` Mesh on both sockets (pass `0 0 0x0818` to revert):

```bash
sudo modprobe msr
sudo python3 -c '
import os, struct, sys, time
core_mv = int(sys.argv[1]); mesh_mv = int(sys.argv[2]); uncore = int(sys.argv[3], 16)
def oc(cpu, dom, mv):
    enc = (int(round(mv * 1.024)) & 0x7FF) << 21
    val = (1 << 63) | (dom << 40) | (0x11 << 32) | enc
    fd = os.open(f"/dev/cpu/{cpu}/msr", os.O_RDWR)
    try:
        os.pwrite(fd, struct.pack("<Q", val), 0x150)
        for _ in range(100):
            if (struct.unpack("<Q", os.pread(fd, 8, 0x150))[0] & (1 << 63)) == 0: break
            time.sleep(0.0005)
    finally: os.close(fd)
for c in range(72): oc(c, 0, core_mv)
for s in (0, 36):
    oc(s, 2, mesh_mv)
    fd = os.open(f"/dev/cpu/{s}/msr", os.O_WRONLY)
    os.pwrite(fd, struct.pack("<Q", uncore), 0x620); os.close(fd)
print(f"Applied Core={core_mv}mV Mesh={mesh_mv}mV Uncore=0x{uncore:04x}")
' -85 -85 0x1818
```

---

## 7. Per-Core FIVR Undervolting (`MSR 0x150` Domain 0 — 72 Independent Rails)

### 7.1 Hardware Per-Core Rail Independence Proof

Live test on Socket 0 (`cpu0` and `cpu1` loaded simultaneously at `36x` INT, Mesh `0 mV`), reading `MSR 0x198[47:32]` (`Vcore = val / 8192 V`) and `MSR 0x150 cmd 0x10` readback:

- **Baseline (`cpu0 = 0 mV`, `cpu1 = 0 mV`)**: `cpu0 = 36x 1107.4 mV`, `cpu1 = 36x 1107.4 mV`.
- **Asymmetric (`cpu0 = -100 mV`, `cpu1 = 0 mV`)**: `cpu0 = 36x 1007.4 mV` (**`-100.0 mV`**, HT sibling `cpu72` readback `-99.6 mV`), `cpu1 = 36x 1107.4 mV` (**`+0.0 mV`**).

Each of the **72 physical cores** (`cpu0..35` on Socket 0, `cpu36..71` on Socket 1) has its own independent hardware FIVR voltage rail; its HT sibling (`cpu+72`) shares the physical core's rail.

### 7.2 Factory 72-Core V/F Spread (`0 mV` Stock) & Empirical Stability Map

Mapping stock `0 mV` Vcore (`36x` INT and `34x` AVX-512) across all 72 cores revealed a **`57.5 mV` VID spread on Socket 0** (`1082.4 – 1139.9 mV`, with 12 high-VID cores at `1139.9 mV` and 8 low-VID cores at `1082.4 – 1095.0 mV`) and a **`27.5 mV` spread on Socket 1** (`1090.0 – 1117.4 mV`, lowest `c65` at `1090.0 mV`).

Checkpointed group sweeps with **Mesh fixed at safe `-85 mV` (`2.4 GHz`)** isolated **Socket 1** as the sole bottleneck of the earlier `-120 mV` uniform freeze — **every single core on Socket 0 is stable all the way down to `-145 mV`** (`+25..+35 mV` deeper than Socket 1!):

| Socket | Core Group | Factory `36x` VID | Verified Passing Limit (`0 MCE`) | Observed Instability Cliff | Tiered Daily Offset (`≥30 mV` Margin) |
| --- | --- | --- | ---: | --- | ---: |
| **Socket 0** | `S0_mid_VID` (16C: `c00–04,07,08,10,17,18,21,22,24–26,31`) | `1107–1115 mV` | **`-155 mV`** | `>-155 mV` | **`-120 mV`** |
| **Socket 0** | `S0_high_VID` (12C: `c09,11–16,19,20,23,27,28`) | `1140 mV` | **`-150 mV`** | `-155 mV` (corrected APEI MCE `APIC 0x1c`) | **`-120 mV`** |
| **Socket 0** | `S0_low_VID` (8C: `c05,06,29,30,32–35`) | `1082–1095 mV` | **`-145 mV`** | `-150 mV` (hard freeze) | **`-115 mV`** |
| **Socket 1** | `S1_wave0` (12C: `c36–47`) | `1107–1117 mV` | **`-130 mV`** | `-135 mV` (hard freeze) | **`-100 mV`** |
| **Socket 1** | `S1_wave2` (12C: `c60–71`, incl. `c65`) | `1090–1115 mV` | **`-120 mV`** | `-125 mV` (hard freeze) | **`-90 mV`** |
| **Socket 1** | `S1_wave1` (12C: `c48–59`) | `1107–1117 mV` | **`-115 mV`** | `-120 mV` (hard freeze) | **`-85 mV`** |
| **Both Mesh** | `Domain 2` (Mesh/Ring @ `2.4 GHz`) | — | **`-110 mV`** | — | **`-85 mV`** |

> [!NOTE]
> **Recovery note after CPU voltage-cliff freezes**: on IMB760, a CPU CATERR/IERR hard freeze from aggressive FIVR undervolting does not cleanly reset via IPMI warm `chassis power reset` (and a brief DC `chassis power cycle` produced a transient single-bit kernel oops on `cpuhp/48`). Use a full **AC (G3) power cycle** (`lab:power cycle --off-seconds 15`) if pushing past safe margins during characterization.

### 7.3 Live A/B/C Validation: Stock `0 mV` vs Uniform `-85 mV` vs Per-Core Tiered

Head-to-head dual-socket validation (Fixed `2.4 GHz` Mesh `0x1818`, `EPP=performance`, DDR4-2800 `17-18-18-45 1N`):

| Workload (Dual-Socket) | Stock `0 mV` | Uniform `-85 mV` (Core & Mesh) | Per-Core Tiered (`S0 -120/-115`, `S1 -100/-85/-90`, Mesh `-85`) | Delta vs Stock / vs Uniform `-85` |
| --- | --- | --- | --- | --- |
| **36C (`18+18`) INT (`3.6 GHz`)** | `229.7 / 217.9 W` (`447.6 W`) | `201.8 / 192.0 W` (`393.8 W`) | **`195.3 / 190.2 W` (`385.5 W`)** | **`-62.1 W` / `-8.3 W`** |
| **72C All-Core INT (`3.0 GHz`)** | `259.9 / 252.0 W` (`511.9 W`) | `224.4 / 212.6 W` (`437.1 W`) | **`215.4 / 216.5 W` (`431.9 W`)** | **`-80.0 W` / `-9.0 W` on S0** |
| **72C All-Core AVX2 (`2.8 GHz`)** | `259.2 / 252.2 W` (`511.4 W`) | `225.7 / 218.9 W` (`444.6 W`) | **`215.8 / 218.1 W` (`433.9 W`)** | **`-77.5 W` / `-10.7 W`** |
| **72C All-Core AVX-512** | `2533 / 2400 MHz` *(throttled!)* `274.0 / 264.7 W` (`538.6 W`) | `2600 / 2599 MHz`, `249.8 / 244.0 W` (`493.9 W`) | **`2599 / 2599 MHz`, `240.9 / 242.9 W` (`483.8 W`)** | **`-54.8 W` / `-10.1 W`**, **`+66/+199 MHz`** |

Extended multi-modal validation (3 cycles of `idle -> 18+18 3.6 GHz INT -> 72C AVX-512`) on the per-core tiered profile passed with **`0` MCE/EDAC errors**, `MSR 0x64F = 0x80800000 / 0x80800000` (zero PROCHOT/VR_THERM/PL1 throttling), and `MB Temp = 45.1 °C`. Socket 0 alone saves an extra **`-8.9..-9.9 W`** below uniform `-85 mV` while preserving `≥30 mV` margin on every core of both sockets.

### 7.4 On-Demand Per-Core Tiered Apply Snippet

```bash
sudo modprobe msr
sudo python3 -c '
import os, struct
def oc(cpu, dom, mv):
    raw = int(round(mv * 1.024)) & 0x7FF
    fd = os.open(f"/dev/cpu/{cpu}/msr", os.O_WRONLY)
    os.pwrite(fd, struct.pack("<Q", (1<<63) | (dom<<40) | (0x11<<32) | (raw<<21)), 0x150)
    os.close(fd)
s0_low = {5, 6, 29, 30, 32, 33, 34, 35}
for c in range(72):
    if c < 36: mv = -115 if c in s0_low else -120
    elif c < 48: mv = -100
    elif c < 60: mv = -85
    else: mv = -90
    oc(c, 0, mv)
for s in (0, 36):
    oc(s, 2, -85)
    fd = os.open(f"/dev/cpu/{s}/msr", os.O_WRONLY)
    os.pwrite(fd, struct.pack("<Q", 0x1818), 0x620); os.close(fd)
print("Applied Per-Core Tiered UV (S0 -120/-115, S1 -100/-85/-90, Mesh -85, Uncore 2.4 GHz)")
'
```
