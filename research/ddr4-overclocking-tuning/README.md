# DDR4 Memory Overclocking & Timing Tuning on Axiomtek IMB760 (Ice Lake-SP)

Empirical memory overclocking, timing-limit characterization, Intel MLC v3.12 benchmarking, and autonomous PEI/DXE rollback diagnostics performed on an Axiomtek IMB760 (dual LGA4189 Ice Lake-SP) stand using `lab:bios`, `lab:timings`, and `lab:bios-flash`.

## 1. Test Configuration

- **Motherboard**: Axiomtek IMB760 / Depo DPC627-A
- **BIOS**: `IMB760 V1.00; patch phase3-hobfix` (UEFI-only defaults, `BiosStateLabBridgeDxe` with PCH `0xCF9` reset fallback, `BiosStateRollbackPei` with GUID-HOB in-place `GetVariable` hook)
- **CPUs**: Dual Intel Ice Lake-SP ES stepping `606A5` (72 physical cores / 144 threads total, CPU `CAPID1` `7f:1e.3 +0x88` supports up to DDR4-3200)
- **DIMMs**: 2×16 GiB **Samsung `M393A2G40DB0-CPB`** (Samsung 4Gb D-die, 2Rx4 DDR4-2133P RDIMM, 1.20 V stock JEDEC `15-15-15-36`, populated 1DPC in `CPU0_DIMM_B1` / `IMC0 CH1` and `CPU1_DIMM_F1` / `IMC2 CH1`)
- **Benchmark & Stress Tooling**: Intel Memory Latency Checker (MLC) v3.12 on Ubuntu 24.04 (`6.8.0-142-generic`)

## 2. Benchmarking & ECC Verification Pitfalls Found

1. **MLC OOM on 32 GiB / 144-thread systems**:
   - Running `mlc --max_bandwidth` or `--peak_injection_bandwidth` with default thread count spawns 144 threads × 200 MiB = ~28.8 GiB and triggers the Linux OOM killer (`exit 137`).
   - Always pass `-X` (1 thread per physical core = 72 threads ≈ 14.4 GiB) or shrink buffer size with `-b`.
2. **2000 MiB idle latency vs 2 MiB THP fragmentation (+9–10 ns artifact)**:
   - Default `mlc --idle_latency` allocates a 2000 MiB buffer. Right after boot it fits in 2 MiB Transparent Huge Pages (THP), reporting true DRAM latency (~54–58 ns). Once background services fragment memory, 2000 MiB falls back to 4 KiB pages and adds ~9–10 ns of STLB/page-walk overhead (~65–68 ns).
   - Setting `transparent_hugepage/enabled = always`, `scaling_governor = performance`, and using `mlc --idle_latency -c0 -i0 -b200000` (195.3 MiB, still ~3.6× larger than Ice Lake-SP's 54 MiB LLC) produces deterministic, noise-free local DRAM latency measurements.
3. **EDAC sysfs vs APEI GHES (`dmesg`) for ECC cleanliness**:
   - On IMB760 with ACPI APEI GHES enabled (`Hardware error from APEI Generic Hardware Error Source: 0`), single-bit corrected DRAM ECC errors can be logged to `dmesg` **while `/sys/devices/system/edac/mc/mc*/ce_count` stays `0`**!
   - Stability verification MUST inspect **both** EDAC sysfs counters and `dmesg` (`hardware error|mce:|corrected error|uncorrected error`) after multi-minute warm read+write stress (`-loaded_latency -X -d0 -R -I -t60` and `-W5 -t60`).

## 3. Unlocking Frequency & Timings Above SPD (`SocketMemoryConfig`)

Setting `Memory Frequency` alone on Ice Lake-SP clamps silently to DIMM SPD (`2133 MT/s`). Exceeding SPD requires all three control knobs plus `Attempt Fast Boot = Disable` while tuning:

| Offset | Width | Field | Verified Values / Notes |
| --- | ---: | --- | --- |
| `0x16e` | 1B | `Enforce POR` | `2` = Disable (required to exceed SPD) |
| `0xb9` | 1B | `Attempt Fast Boot` | `0` = Disable during tuning (`1` = Enable) |
| `0xd1` | 1B | `XMP Profile` | `1` = Manual (required for custom frequency/timings) |
| `0xe3` | 1B | `Memory Frequency` | `11=2133, 12=2200, 13=2400, 14=2600, 15=2666, 16=2800, 17=2933, 18=3000, 19=3200` |
| `0xe4` | 2B | `Memory Voltage` | mV (`1200..1350`; note `UncoreInitPeim` clamps standard 1.2V VRM rails via `sub_FFC7D3AB` guard) |
| `0xe0` | 1B | `Command Timing` | `0=Auto, 1=1N, 2=2N, 3=3N` |
| `0xd2` | 1B | `CAS Latency (tCL)` | tCK |
| `0xd3` | 1B | `tRP` | tCK |
| `0xd4` | 1B | `tRCD` | tCK |
| `0xd5` | 1B | `tRAS` | tCK (MRC enforces a 32 ns JEDEC floor: `48` tCK at 3000 MT/s) |
| `0xdf` | 1B | `tRC` | tCK |
| `0xde` | 1B | `tCWL` | tCK (even values per DDR4 MR2) |
| `0xd7` | 2B | `tRFC` | tCK (`0..1023`) |
| `0xe1` | 2B | `Refresh Rate (tREFI)` | tCK (`0..32767`; stock 7.8 µs = `11699` at 3000 MT/s) |
| `0xd6` | 1B | `tWR` | tCK (DDR4 MR0 couples `tWR = 2 * tRTP`) |
| `0xdb` | 1B | `tRTP` | tCK |
| `0xd9` | 1B | `tRRD` (`tRRD_S`) | tCK |
| `0xda` | 1B | `tRRD_L` | tCK |
| `0xdc` | 1B | `tWTR` | tCK |
| `0xdd` | 1B | `tFAW` | tCK |
| `0x6` | 1B | `Page Policy` | `1=Closed, 2=Adaptive` (default `2`) |
| `0x7` | 1B | `Patrol Scrub` | `0=Disabled, 1=Enabled, 2=Enable at End of POST` |

## 4. Frequency & Timing Sweep Progression

| Stage | Frequency | Applied Timings (`CL-RCD-RP-RAS CR`, `tRC/tCWL`) | `tRFC / tREFI` | Idle Lat | Peak ALL Reads (`-X`) | Peak Stream-Triad (`-X`) | Loaded `-R -I` | Result / ECC |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | --- |
| **Stock 2133** | 2133 MT/s (`16×133`) | `15-15-15-36 1N`, `50/14` | `278 / 8320` | 67.0 ns | 30,966 MB/s | 29,266 MB/s | 31,169 MB/s | Clean (`0 CE / 0 MCE`) |
| **2400 @ 1.20 V** | 2400 MT/s (`18×133`) | `17-17-17-40 1N`, `57/16` | `313 / 9360` | 63.5 ns | 34,374 MB/s | 32,087 MB/s | 34,692 MB/s | Clean (`0 CE / 0 MCE`) |
| **2667 @ 1.20 V** | 2667 MT/s (`20×133`) | `19-19-19-44 1N`, `63/18` | `347 / 10400` | 61.8 ns | 38,365 MB/s | 35,220 MB/s | 38,743 MB/s | Clean (`0 CE / 0 MCE`) |
| **2933 @ 1.35 V** | 2933 MT/s (`22×133`) | `21-21-21-49 1N`, `69/20` | `382 / 11440` | 61.6 ns | 41,592 MB/s | 37,984 MB/s | 42,081 MB/s | Clean (`0 CE / 0 MCE`) |
| **3000 Auto** | 3000 MT/s (`30×100`) | `22-22-22-52 1N`, `71/20` | `390 / 11699` | 61.6 ns | 42,533 MB/s | 38,585 MB/s | 42,932 MB/s | Clean (`0 CE / 0 MCE`) |
| **3200 1N / 2N** | 3200 MT/s (`24×133`) | `22-22-22-52 1N` / `24-24-24-56 2N` | — | — | — | — | — | Failed MRC (`0xbd -> 0xaf`), auto-rollback `0xe2` |
| **3000 18-19-19** | 3000 MT/s | `18-19-19-48 1N`, `59/18` | `390 / 11699` | 57.8 ns | 42,805 MB/s | 39,384 MB/s | 43,250 MB/s | Clean (`0 CE / 0 MCE`) |
| **3000 16-17-17 / 16-19-18** | 3000 MT/s | `tCL=16`, `tCWL=16` | — | — | — | — | — | Failed MRC (`0xbd 0x30/0x31`), auto-rollback `0xe2` |
| **3000 18-18-18** | 3000 MT/s | `18-18-18-48 1N`, `56/16` | `390 / 11699` | — | 42,857 MB/s | 39,531 MB/s | 43,121 MB/s | Clean (short test) |
| **3000 18-19-19 + Ref** | 3000 MT/s | `18-19-19-48 1N`, `59/18` | `300 / 32767` | 54.6 ns* | 44,330 MB/s | 40,672 MB/s | 44,750 MB/s | Clean (short test, `Patrol Scrub=Off`) |
| **3000 17-18-18 Max** | 3000 MT/s | `17-18-18-48 1N`, `56/16` | `300 / 32767` | 54.2 ns* | 44,544 MB/s (`45,221` max) | 41,013 MB/s (`41,324` max) | 44,840 MB/s | **7× APEI single-bit ECC** on `node:1` after 4 min warm load |
| **3000 Final Stable** | **3000 MT/s** | **`18-19-19-48 1N`, `59/18`** | **`320 / 24000`** | **55.0 ns*** | **44,254 MB/s (`44,910` max)** | **40,478 MB/s (`40,821` max)** | **44,542 MB/s** | **100% Clean (`0 CE / 0 UE / 0 MCE`, 7 min full stress)** |

> \* Measured with `THP=always` and `-c0 -i0 -b200000` (sequential); final random idle latency (`-r`): **67.2 ns**.

### Observed Hardware Walls & MRC Failure Signatures

- **DDR4-3200 (`0xbd -> 0xaf 0xaf`)**: Samsung 4Gb D-die 2133P RDIMMs cannot pass Ice Lake-SP MRC Rx/Tx eye training at 3200 MT/s even at `CR=2N` and `24-24-24-56`. Peak stable clock is **DDR4-3000 (`1500 MHz`, `30×100`, `CR=1N`)** (+40.6% over SPD).
- **`tCL=16` at 3000 MT/s (`0xbd 0x30/0x31`)**: 10.67 ns CAS latency maps out both channels during MRC training.
- **`tRFC < 300` and secondary tightening at 3000 MT/s (`0xb9 0x30`)**: On 3000 MT/s with tight primaries, reducing `tRFC` below `300` (`280/250/240`) or tightening `tRRD_S=4, tRRD_L=6`, `tWTR=6..8`, or `tWR=14..18` fails MRC step `0xb9` (turnaround / write-recovery margin).
- **Warm refresh / primary boundary (`tREFI=32767` + `17-18-18` + `tRFC=300`)**: Booted and passed short benchmarks cleanly (peaking at `45,221 MB/s` `--max_bandwidth`), but after 4 minutes of continuous full-bandwidth traffic, `node:1` (`CPU1_DIMM_F1`) logged 7 corrected single-bit ECC errors at random physical addresses via APEI GHES. Backing off 1 notch to `18-19-19-48, tRC=59, tCWL=18, tRFC=320 (213.3 ns), tREFI=24000 (16.0 µs, 2× JEDEC)` eliminated all ECC errors (`0 CE / 0 UE / 0 MCE` over 7 minutes of continuous MLC + 60 s read-integrity + 60 s 1:1 read/write stress) while retaining **99.3% of peak bandwidth (`44,910 MB/s` max = 93.6% of theoretical 48 GB/s 2-channel ceiling)**.

## 5. Final Verified Profile (`lab:timings` + MLC)

```text
Socket 0 [SAD 0000:7e:00.1 MMIO 0xc6000000] — DDR4-3000 (1500 MHz, tCK=0.6667 ns, ratio=30x100)
  IMC0 CH1 [0xc6124000] (DIMM0:2R)
    Primary:   18-19/19-19-48  CR=1N  tRC=59  tCWL=18
    Refresh:   tRFC=320 (213.3 ns)  tREFI=24000 (16 us)
    Secondary: tWR=23  tRTP=12  tRRD_S=6  tRRD_L=8  tFAW=16  tWTR_S=5  tWTR_L=12  tCCD_S=4  tCCD_L=8
    PowerDown: tCKE=8  tXP=9  tPRPDEN=2  tRDPDEN=23  tWRPDEN=45  tRDPRE=31  tWRPRE=45  tWRAP=64
    TurnSG/SR: RRSG=8 WWSG=8 RWSG=13 WRSG=34 | RRSR=4 WWSR=4 RWSR=13 WRSR=27
    TurnDR/DD: RRDR=7 WWDR=8 RWDR=14 WRDR=6 | RRDD=11 WWDD=10 RWDD=21 WRDD=11

Socket 1 [SAD 0000:fe:00.1 MMIO 0xfb800000] — DDR4-3000 (1500 MHz, tCK=0.6667 ns, ratio=30x100)
  IMC2 CH1 [0xfba24000] (DIMM0:2R) — identical timings
```

| Metric (Intel MLC v3.12, `-X`) | Stock 2133 | Final 3000 Stable | Delta |
| --- | ---: | ---: | ---: |
| Idle Latency (seq, local) | 67.0 ns | **55.0 ns** | **-12.0 ns (-17.9%)** |
| Idle Latency (random, local) | — | **67.2 ns** | — |
| Peak Injection — ALL Reads | 30,966 MB/s | **44,254 MB/s** | **+42.9%** |
| Peak Injection — Stream-Triad | 29,266 MB/s | **40,478 MB/s** | **+38.3%** |
| Max Bandwidth — ALL Reads | — | **44,910 MB/s** | **+45.0% vs stock peak** |
| Max Bandwidth — Stream-Triad | — | **40,821 MB/s** | **+39.5% vs stock peak** |
| Max Bandwidth — 1:1 Read-NT Write | — | **41,705 MB/s** | — |
| 60 s Read Integrity (`-R -I -t60`) | — | **44,542 MB/s** | **0 errors** |
| 60 s 1:1 Read+Write (`-W5 -t60`) | — | **38,661 MB/s** | **0 errors** |
| EDAC CE / UE / APEI MCE | `0 / 0 / 0` | **`0 / 0 / 0`** | **100% ECC-clean** |

### Reproducible `lab:bios set` Command

```bash
deno task lab:bios set \
  SocketMemoryConfig:0x16e=2 \
  SocketMemoryConfig:0xb9=0 \
  SocketMemoryConfig:0xd1=1 \
  SocketMemoryConfig:0xe3=18 \
  SocketMemoryConfig:0xe4=1350 \
  SocketMemoryConfig:0xe0=1 \
  SocketMemoryConfig:0xd2=18 \
  SocketMemoryConfig:0xd3=19 \
  SocketMemoryConfig:0xd4=19 \
  SocketMemoryConfig:0xd5=40 \
  SocketMemoryConfig:0xdf=59 \
  SocketMemoryConfig:0xde=18 \
  SocketMemoryConfig:0xd7=320 \
  SocketMemoryConfig:0xe1=24000 \
  SocketMemoryConfig:0x7=0 \
  --reboot --wait
```

## 6. Firmware Automation Bugs Diagnosed Live (via IDA Pro) & Fixed

During aggressive overclock testing, two subtle BIOS automation bugs surfaced and were root-caused with IDA Pro Hex-Rays against `PeiCore`, `DxeIpl`, and `NvramPei`:

1. **POST `0x4f` crash during `0xe1`/`0xe2` rollback (`NvramPei` DRAM shadow clash)**:
   - **Root cause**: Decompiling `NvramPei` (`sub_FFD93A7E`) revealed that after `PeiInstallPeiMemory`, `PeiCore` shadows `NvramPei` into permanent DRAM and re-invokes its entry point (`RegisterForShadow == EFI_ALREADY_STARTED`). `NvramPei` then calls `LocatePpi(gEfiPeiReadOnlyVariable2PpiGuid, 0, &Desc, &v44)` and overwrites `v44[0]`/`v44[1]` with its DRAM `GetVariable`/`GetNextVariableName` pointers, assuming `v44` is still its own 172-byte private `NVRAM_STORE_INFO` struct. Because our earlier `BiosStateRollbackPei` used `ReInstallPpi` with a custom `SHADOW_VAR_CONTEXT`, `NvramPei` overwrote our vtable and crashed on the very first `DxeIpl` (`0x4f`) `GetVariable("MemoryTypeInformation")` call.
   - **Fix** (promoted to `firmware/ami-bios/components/bios-state-rollback/BiosStateRollbackPei.c`): Store the rollback snapshot and `OrigGetVariable` in a standard `EFI_HOB_TYPE_GUID_EXTENSION` HOB (automatically migrated by `PeiCore` from CAR to DRAM) and patch `RealVarPpi->GetVariable` **in place without `ReInstallPpi`**. `NvramPei`'s private struct stays intact, cleanly restores its DRAM pointers after MRC finishes, and passes `0x4f -> 0x33 -> 0x60 -> DXE -> OS` reliably across 8+ live `0xe1`/`0xe2` rollbacks.
2. **2-reboot apply latency in `BiosStateLabBridgeDxe`**:
   - **Root cause**: `BiosStateLabBridgeDxe` dispatches before `ResetSystemRuntimeDxe` installs `gEfiResetArchProtocolGuid`, so `Runtime->ResetSystem(EfiResetCold)` returned without resetting.
   - **Fix** (promoted to `firmware/ami-bios/components/bios-state-lab-bridge/BiosStateLabBridge.c`): Added an Intel PCH `0xCF9` (`0x06`/`0x0E`) fallback reset right after `Runtime->ResetSystem(...)` (only triggered after `BslRequest` is deleted), cutting every `lab:bios set --reboot --wait` iteration from 2 reboots to 1 (~75 s end-to-end).
