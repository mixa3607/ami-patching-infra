# Ice Lake-SP CPU Overclocking, Undervolting & VRM Telemetry (Axiomtek IMB760)

IDA Pro reverse-engineering of the Axiomtek IMB760 AMI Aptio `V1.00` BIOS and MegaRAC SP BMC firmware, paired with live-stand characterization of **Dual Intel Ice Lake-SP ES stepping `606A5`** (2×36C / 144T, microcode `0xc0002f0`, 270 W TDP/socket).

> [!WARNING]
> **No real VRM PMBus temperature sensor is exposed over I2C** to Linux or MegaRAC SP on IMB760, and MegaRAC's `CPU1_TEMP` / `SYS2/CPU2_TEMP` SDR sensors actually read M.2/Eth board thermistors (`nct7802@2f`), **not** the CPUs or VRMs. Keep high-power tests short (<60 s), watch `MSR 0x64F` (`VR_THERM_ALERT` bit 6/22) + `nct7802@28 temp3`, and read [`vrm-i2c-telemetry.md`](vrm-i2c-telemetry.md) before pushing power limits.

## Document Map

| Document | Scope |
| --- | --- |
| [`recipe.md`](recipe.md) | **Ready-to-use deployment recipe**: exact `lab:bios set` command (BIOS NVRAM) vs Linux boot script & `systemd` unit (`EPP=performance`, Mesh `2.4 GHz`, `-85 mV` FIVR) + post-boot verification one-liner. |
| [`bios-and-fivr-tuning.md`](bios-and-fivr-tuning.md) | IDA Pro BIOS OC/PPM/clocking audit, verified `lab:bios set` profile, fixed 2.4 GHz Mesh, unlocked RAPL vs `VR_TDC`, uniform & **72-core per-core FIVR undervolt curve (`S0 -120/-115`, `S1 -100/-85/-90 mV`)**, and manual on-demand apply snippets. |
| [`frequency-limits-and-sst.md`](frequency-limits-and-sst.md) | Exhaustive frequency-ceiling audit (pre-EOP ME/SPS `4.4.3.263` ICC `0x14/0x1A/0x1B`, PCH P2SB `PID_ICC` SAI lock & BAR0 SMM trap, `MSR 0x1AE`/`0x150` AVX offset, B2P) + live-verified **Intel SST-TF / SST-CP / SST-BF / dynamic SST-PP Level 3 A/B** characterization. |
| [`tier1-latency-prefetch.md`](tier1-latency-prefetch.md) | Controlled A/B tuning of `GPSS=0`, `EPP/EPB`, and Uncore prefetchers (`XPT/KTI/XPT Remote/RdCur/Stale AtoS`): `3.05×` faster C6 wake-up bursts, `47.8 ns` local DRAM latency (`-11.8%`), and `-16..-19 ns` cross-socket UPI latency. |
| [`vrm-i2c-telemetry.md`](vrm-i2c-telemetry.md) | Host `i2c-0` (`PCA9548A @ 0x70`) & BMC `i2c-0..8` / ADC / PECI / MegaRAC PDK audit, IDA Pro analysis of PCU B2P SVID commands (`0x04`, `0x87`, `0x80`), and empirical 25 s load-delta mapping of every board sensor. |
| [`roadmap.md`](roadmap.md) | Prioritized backlog of all remaining CPU, Uncore/Mesh, FIVR, PCIe, VDIMM (`1.35 V` SVID), and memory-topology tuning ideas with exact BIOS offsets and next experiments. |

## Executive Summary (Verified on Live Stand)

Hardware baseline: IMB760 (`phase3-hobfix`), C621A PCH, SPS `4.4.3.263`, DDR4-3000 `18-19-19-48 1N` ([`../ddr4-overclocking-tuning/`](../ddr4-overclocking-tuning/README.md)).

| Metric | Stock BIOS (`MWAIT/C6=Off`, SSC Auto) | Tuned BIOS (`MWAIT/C6=On`, SSC Off) | Tuned BIOS + Daily Runtime (`-85/-85 mV`, Mesh `2400 MHz`) |
| --- | --- | --- | --- |
| **BCLK / TSC** | `99.766 MHz` (`2194.843 MHz`) | **`100.000 MHz` (`2200.000 MHz`)** | **`100.000 MHz`** (`+0.24%`) |
| **Idle (P0 / P1 / Wall AC)** | `126.8 / 124.4 W` (`306 W` wall, `45/41 °C`) | `43.1 / 39.0 W` (`154 W` wall, `35/32 °C`) | **`42.9 / 38.5 W` (Mesh 2400!)** (`-152 W` wall) |
| **1T / 18T / 36T INT** | `2993 MHz` (trapped at 36C bin) | **`3600 / 3582 / 3580 MHz`** (`+20%`) | **`3580 MHz`**, `183 / 178 W` (`-60 W` vs stock V) |
| **72T INT (all-core)** | `2993 MHz` (`248/241 W`) | `3000 MHz` (`241/240 W`) | **`3000 MHz`, `208 / 203 W`** (`-70 W`, `49/48 °C`) |
| **72T AVX2 FMA** | `2793 MHz` (`255/249 W`) | `2800 MHz` (`252/247 W`) | **`2800 MHz`, `221 / 216 W`** (`-62 W`, `52/52 °C`) |
| **72T AVX-512 FMA** | `2576 MHz`, Mesh `1800` (`269/269 W`) | `2579 MHz`, Mesh `1800` (`271/270 W`) | **`2600 MHz`, Mesh `2400`, `252 / 248 W`** (`+5.5%` score, `-40 W`) |
| **MLC Idle Latency (seq/rnd)** | `54.8 / 67.9 ns` | **`47.8 / 60.1 ns`** (`XPT/KTI/Stale AtoS`) | **`47.8 / 60.1 ns`**, cross-socket `111.6–117.9 ns` (`-15..19 ns`), `0 ECC / 0 MCE` |

## Key Takeaways

1. **Stock BIOS left huge performance and efficiency on the table**: disabling `Monitor MWAIT` and `C6` prevented `intel_idle` from loading, trapping even 1-thread loads at `2.99 GHz` instead of `3.60 GHz` and wasting `152 W` AC at idle.
2. **FIVR OC Mailbox (`MSR 0x150`) is unlocked** on these `606A5` ES CPUs (`OC_LOCK=0`), even though `OC_BINS=0` clamps upward ratio overrides. All **72 physical cores have independent hardware FIVR rails** (Domain 0), alongside per-socket Mesh (Domain 2) and SA/Uncore (Domain 3). Socket 0 silicon is significantly stronger (`-145..-155 mV`) than Socket 1 (`-115..-130 mV`); a per-core tiered profile (`S0 -120/-115 mV`, `S1 -100/-85/-90 mV`, Mesh `-85 mV`, `≥30 mV` margin everywhere) saves an extra `-8..-11 W` beyond uniform `-85 mV` (`-55..-80 W` vs stock) with `0 MCE`.
3. **No runtime autostart is installed**: BIOS NVRAM holds the safe permanent settings (`MWAIT/C6`, `SSC=Off`, `EET=Off`, `APS rocketing`, `RAPL CSR Lock=0`), while undervolt & fixed Mesh remain manual/on-demand during testing.
4. **Next priority**: establish physical/hardware VRM thermal visibility (external probe / visual VRM IC check / optional OpenBMC PECI check) before executing the tuning roadmap in [`roadmap.md`](roadmap.md).
