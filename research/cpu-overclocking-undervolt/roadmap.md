# Optimization Roadmap (Remaining Potential Boosts)

Structured backlog of every remaining performance, latency, efficiency, and memory-overclocking opportunity identified during the Axiomtek IMB760 BIOS/BMC audit and live Ice Lake-SP ES `606A5` testing.

Back to overview: [`README.md`](README.md).

## Tier 0 — Prerequisite Blocker (Active Focus)

| # | Item | Why It Matters | Next Step |
| --- | --- | --- | --- |
| **0.1** | **Real VRM temperature visibility** | No PMBus VRM telemetry exists on Host/BMC I2C ([`vrm-i2c-telemetry.md`](vrm-i2c-telemetry.md)); pushing sustained power or raising `VR_TDC` without real MOSFET/choke temps risks VRM damage. | Read VRM controller markings on PCB, check for PMBus test header, take IR/thermocouple readings under 60 s load, and test whether OpenBMC PECI works. |

## Tier 1 — Low-Risk BIOS & Runtime Wins (Latency, Responsiveness, Bandwidth)

| # | Optimization | Exact Knob / Interface | Current State | Expected Gain |
| --- | --- | --- | --- | --- |
| **1.1** | **Turbo ramp & HWP bias (`GPSS`, `EPP`, `EPB`)** | `SocketPowerManagementConfig:0x5` (`GPSS`), `0xf` (`EPP`), `0x51/0x52` (`BIOS Controls EPB` / `EPB=0`) + Linux `EPP=performance` | **Done** ([`tier1-latency-prefetch.md`](tier1-latency-prefetch.md)) | **Verified**: `3.05×` faster C6 wake bursts (`7552 → 2479 us`), `+49..+102%` 1T strided BW, `0 W` idle penalty for Linux `EPP=0` (`+2 W`/socket for BIOS EPB). |
| **1.2** | **Cache, XPT & UPI prefetchers** | `SocketMpLinkConfig:0x1c` (`XPT`), `0x1d` (`KTI`), `0x1e` (`XPT Remote`), `0x1f=0` (`RdCur suppress=Off`), `0x25` (`Stale AtoS`); `0x142` (`AMP`, `#GP` on `606A5`) | **Done** ([`tier1-latency-prefetch.md`](tier1-latency-prefetch.md)) | **Verified**: local DRAM latency **`54.2 → 47.8 ns` (`-11.8%`)**, random `66.3 → 60.1 ns` (`-9.4%`), cross-socket **`-15.9..-19.1 ns`**, `1:1 R-W +214 MB/s`, `0 W` idle overhead, `0 ECC`. |
| **1.3** | **18+18 core pinning (`cpuset` / `taskset`)** | Linux scheduler / `taskset` / `systemd` slice | Unpinned | Keeps ≤36T workloads inside the **≤18C/socket `3.60 GHz` turbo bin** instead of spilling onto >18 cores per socket and dropping to `3.00–3.50 GHz` (**up to `+20%` clock**). |
| **1.4** | **PCIe `MaxPayloadSize` (MPS) & `MRRS`** | `SocketIioConfig` per-port `MPSS` (`Auto`) & `MRRS` (`Auto`) | **Done** ([`tier1-latency-prefetch.md`](tier1-latency-prefetch.md)) | **Verified optimal in stock `Auto`**: CPU0 `IOU0` (`16:02..05`) negotiates `512 B` (Kingston NV3) / `256 B` (Samsung PM9A1 max) + `MRRS 4096 B`, `ExtTag+`, `RlxdOrd+`, `NoSnoop+`. 4× NVMe Gen4 hit **`21.4 GB/s`** seq & **`2.46M IOPS`** 4k randread. |

## Tier 2 — Deep FIVR, Power & Frequency Tuning (Validate After Tier 0)

| # | Optimization | Exact Knob / Interface | Current State | Expected Gain & Risk |
| --- | --- | --- | --- | --- |
| **2.1** | **Domain 3 (SA / Uncore) FIVR undervolt** | `MSR 0x150` `cmd 0x11`, Domain `3` (per-socket) | `0 mV` (`-50 mV` probe returned `rc=0x00`) | Further cuts socket idle/uncore power and frees thermal/current headroom for Core + Mesh. Test stability with `MLC` + PCIe/NVMe I/O + UPI cross-socket traffic. |
| **2.2** | **Per-core FIVR curve optimization** | `MSR 0x150` `cmd 0x11`, Domain `0` (`cpu0..71` individually) | **Done** ([`bios-and-fivr-tuning.md`](bios-and-fivr-tuning.md#7-per-core-fivr-undervolting-msr-0x150-domain-0--72-independent-rails)) | **Verified live**: 72 independent hardware FIVR rails confirmed (`-100.0 mV` on `cpu0`, `+0.0 mV` on `cpu1`). Socket 0 passes `-145..-155 mV` across all 36 cores while Socket 1 cliffs at `-120..-135 mV`. Tiered daily profile (`S0 -120/-115`, `S1 -100/-85/-90`, Mesh `-85`, `≥30 mV` margin everywhere) saves an extra **`-8.3..-10.7 W`** below uniform `-85 mV` (`-55..-80 W` vs stock, `0 MCE`). |
| **2.3** | **`VCCIN` SVID input voltage tuning** | `MSR 0x150` `cmd 0x12` (`GET_SVID_CFG`, verified `rc=0x00`) / `cmd 0x13` (`SET_SVID_CFG`) | Default (`0x00000000`) | Slightly reducing `VCCIN` (external VRM output feeding CPU FIVRs) directly reduces both **external VRM dissipation** and **on-die FIVR dropout heat**. High sensitivity — sweep in small steps with careful MCE/hang logging. |
| **2.4** | **AVX Licence Pre-Grant** | `SocketPowerManagementConfig:0x1d` / `0x1e` | Default (Off) | Eliminates the brief stall/frequency-transition hiccup on short AVX2/AVX-512 bursts (trade-off: keeps AVX voltage guardband active if over-used; benchmark on target workloads). |
| **2.5** | **Intel Speed Select Technology (SST-TF / BF / CP / PP)** | `/dev/isst_interface` + `intel-speed-select` (`Dynamic SST-PP = 1`, `Config TDP Lock = 0`) | **Done (L0 + L3 A/B)** ([`frequency-limits-and-sst.md`](frequency-limits-and-sst.md)) | **Verified live**: dynamic `SST-PP Level 3` (`-l 3 -o`, zero reboot!) boosts `SST-TF HP=16 AVX-512` by **`+300 MHz` HP / `+200 MHz` LP (`+11.2%` HP, `+2.8%` total GFLOP/s even with 4 fewer cores)** and `HP=8 AVX-512` by `+200 MHz`; static BIOS `0x7=0, 0x6=3` hangs IMB760 PEI at `0xee`. On Level 0 (`36C`), SST-TF holds `16 HP` @ `3600 MHz` (`+20%`), `32 HP` @ `3500 MHz`, `48 HP` @ `3200 MHz`; SST-BF raises `TjMax` `106→110 °C`. |
| **2.6** | **`VR_TDC` / `MSR 0x601` (`VR_CURRENT_CONFIG`)** | `MSR 0x601` (`0x0c70 = 398 A`, `LOCK=0`) + unlocked `7f:1e.0 +0xe8/ec` | Stock `270 W` / `VR_TDC` active under `0 mV` AVX-512 | **Blocked on Tier 0.** Only test raising sustained power/current limits after external VRM temp measurements prove safe MOSFET thermal margin. |

## Tier 3 — Memory Subsystem & BIOS Firmware Patching

| # | Optimization | Exact Path | Current State | Expected Gain & Notes |
| --- | --- | --- | --- | --- |
| **3.1** | **VDIMM `1.35 V` SVID override (BIOS patch)** | `UncoreInitPeim`: `sub_FFC7D3AB` (1.2 V clamp) + **`sub_FFCE8BF4` (`B2P cmd 0x80` over SVID DRAM VRs `0x10/0x12/0x14/0x16`, `900..1850 mV`)** | Locked to `1.20 V` | IDA Pro proved DRAM VDDQ is programmed over CPU SVID via `B2P cmd 0x80` in `sub_FFCE8BF4`! Patching/invoking `1.35 V` (`0x546`) unlocks DDR4-3200 or DDR4-3000 `CL16` on existing sticks (see [`../ddr4-overclocking-tuning/`](../ddr4-overclocking-tuning/README.md)). |
| **3.2** | **4-channel / 8-channel DIMM population + `SNC2`** | Hardware DIMMs + `SocketMpLinkConfig:0x19` (`SNC2`) | 2×16 GiB = **1 channel/socket** out of 8 | Single largest hardware bottleneck (`~45 GB/s` total vs `~180–320 GB/s` with 4ch–8ch/socket). Enabling `SNC2` (Sub-NUMA Clustering) cuts local memory latency further once multi-channel DIMMs are populated. |

## Suggested Execution Order

1. **Tier 0** (physical VRM temperature baseline + VRM controller ID — *Tier 1.1, 1.2, 1.4 all completed!*)
2. **Production migration** (transfer BIOS profile + `SNC2` to the 16-DIMM host; keep Tier 1.3 18+18 pinning / NUMA-local I/O affinity for workloads)
3. **Tier 2.1 + 2.3** (Domain 3 SA undervolt + `VCCIN` tuning — *Tier 2.2 per-core FIVR & Tier 2.5 SST-TF/BF/PP L3 A/B completed!*)
4. **Tier 3.1** (`UncoreInitPeim` `1.35 V` VDIMM patch experiment in isolated recovery-ready build)
