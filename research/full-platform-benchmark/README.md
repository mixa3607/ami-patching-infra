# Full-Platform 16-DIMM Benchmark & Mixed Hynix DDR4 Overclocking (Axiomtek IMB760)

Repeatable 3-stage benchmark characterization (Stock → RAM OC → Full RAM OC + CPU/BIOS/SNC2/Undervolt) on a fully populated **Axiomtek IMB760 / Dual Intel Ice Lake-SP ES `606A5`** stand (**72C / 144T, 256 GiB = 16×16 GiB RDIMM, 8 channels/socket**).

## 1. Hardware & Test Environment

- **Board / BIOS**: Axiomtek IMB760, `IMB760 V1.00; patch phase3-hobfix`
- **CPUs**: 2× Intel Ice Lake-SP ES stepping `606A5` (72 cores / 144 threads, 270 W TDP/socket)
- **Memory (16×16 GiB = 256 GiB, 1DPC across all 16 channels, 1.20 V locked VDIMM)**:
  - **12 DIMMs** (CPU0 `A1..H1`, CPU1 `A1..D1`): **Hynix `HMA42GR7MFR4N-TF`** — 2Rx4, 4Gb M-die (`MFR`), DDR4-2133P (`15-15-15-36`, `tRFC=278` / `260.6 ns`)
  - **4 DIMMs** (CPU1 `E1..H1`): **Hynix `HMA82GR7JJR4N-VK`** — 1Rx4, 8Gb J-die (`JJR`), DDR4-2666V (`19-19-19-43`, `tRFC=374` / `350.6 ns` at 2133, `467` at 2667, `490` at 2800)
- **OS / Kernel**: Ubuntu 24.04.4 LTS (`6.8.0-142-generic`, `mitigations=off pcie_aspm=off intel_iommu=on iommu=pt`)
- **Installed Benchmark Suite** (`/opt/bench/` on `kube-worker7`, driven by [`run-suite.sh`](run-suite.sh)):
  - Intel MLC v3.12 (`mlc`)
  - 7-Zip 23.01 (`7z`)
  - Valkey 7.2.14 / `valkey-benchmark` 7.2.4 (systemd unit disabled; ephemeral server spawned per run)
  - y-cruncher v0.8.7.9547 (dynamic Linux build with `libnuma1` + `libtbb12`)
  - Blender Benchmark CLI 3.3.0 (Blender 5.3.0: `monster`, `junkshop`, `classroom`)
  - Geekbench 6.7.1 CPU

### Running the Suite

Raw outputs from all three stages and the two 3-minute stress runs (`16-17-17` vs `17-18-18`) are archived under [`results/`](results/) (Geekbench claim keys redacted, Blender progress stderr omitted).

```bash
# Full 6-benchmark stage run (saves logs + MSR/thermal/ECC snapshots to /opt/bench/results/)
/opt/bench/run-suite.sh <stage-name> full

# Quick iteration (MLC + 7-Zip + Valkey + y-cruncher 1B)
/opt/bench/run-suite.sh <stage-name> quick

# RAM OC warm stability validation (MLC 60s -R -I + MLC 60s -W5 + y-cruncher VT3 64G 60s)
/opt/bench/run-suite.sh <stage-name> stress
```

---

## 2. 16×16 GiB Mixed Hynix DDR4 Overclocking Sweep

### Critical Discovery: Whitley MRC `CLTT` Bandwidth Throttle Bug on Non-POR `100 MHz` Refclk Bins (`DDR4-2800`)

With all 16 DIMMs populated, stepping from POR `DDR4-2667` (`20×133.33`) to non-POR `DDR4-2800` (`28×100`) trained all 16 channels (`251 GiB`, 0 ECC) and kept 8-way interleaving intact (`perf stat` confirmed identical `25.4 GiB` CAS reads across all 8 channels), **yet system read bandwidth collapsed from `296 GB/s` to `34.5 GB/s` (`~2.15 GB/s/channel`, `1189 ns` loaded latency)**.

- **Root cause**: Default `SocketMemoryConfig:0xc9` (`Throttling Mode = 2 [CLTT]`) lacks a thermal throttling table entry for non-POR `DDR4-2800` on 16-DIMM population and falls back to an extreme hard bandwidth cap.
- **Fix**: Setting **`SocketMemoryConfig:0xc9=0` (`Throttling Mode = Disable`)** immediately restored full speed (**`34.5 → 304.5 GB/s`**, `8.8×` jump, `253.9 ns` loaded latency).

### Sweep Progression

| Step | Freq | Timings (`CL-RCD-RP-RAS CR`, `tRC/tCWL`) | `tRFC` / `tREFI` | Idle Seq / Rnd | Peak ALL Reads (`-X`) | Stability / ECC Result |
| --- | --- | --- | --- | ---: | ---: | --- |
| Stock 2133 | 2133 (`16×133`) | `15-15-15-36 1N`, `50/14` | `278/374` / `8320` | `66.7 / 76.5 ns` | `241,627 MB/s` | Clean (`0 CE / 0 MCE`) |
| 2667 Auto | 2667 (`20×133`) | `18-18-18-44` / `19-19-19-43 1N`, `62/18` | `347/467` / `10400` | `62.3 / — ns` | `295,942 MB/s` | Clean (`0 CE / 0 MCE`) |
| 2933 Auto / `22-22-22 1N` / `24-24-24 2N` | 2933 (`22×133`) | Auto / `22-22-22-52 1N` / `24-24-24-56 2N` | Auto | — | — | Failed MRC `0xb7` (`0xe2` rollback) — hard 1.20 V M-die wall |
| 2800 Auto (`CLTT=On`) | 2800 (`28×100`) | `19-19-19-47` / `20-20-20-45 1N`, `66/18` | `364/490` / `10919` | `61.2 / — ns` | `34,536 MB/s` | MRC `CLTT` throttle bug (~2.15 GB/s/ch cap) |
| 2800 Auto (`CLTT=Off`) | 2800 (`28×100`) | `19-19-19-47` / `20-20-20-45 1N`, `66/18` | `364/490` / `10919` | `63.3 / — ns` | `304,471 MB/s` | Clean (`0 CE / 0 MCE`), throttle fixed |
| 2800 `15-16-16-45 1N` | 2800 (`28×100`) | `15-16-16-45 1N`, `56/16` | Auto / `24000` | — | — | Failed MRC `0xbd 0x31 -> 0xaf` (AC cycle rollback) |
| 2800 `tRFC=360` | 2800 (`28×100`) | `16-17-17-45 1N`, `58/16` | `360` / `28000` | — | — | Failed MRC `0xb9 0x30` (too tight for 8Gb J-die) |
| 2800 `16-17-17-45 1N` | 2800 (`28×100`) | `16-17-17-45 1N`, `58/16` | `364/490` / `24000` | `58.2 / 66.2 ns` | `321,833 MB/s` | Passed short tests; **4× APEI single-bit ECC** on `node:0` in 3-min stress |
| **2800 Final Stable** | **2800 (`28×100`)** | **`17-18-18-45 1N`, `60/16`** | **`Auto (364/490)` / `24000`** | **`57.8 / 67.0 ns`** | **`321,985 MB/s` (`338,312` peak)** | **100% Clean (`0 CE / 0 UE / 0 MCE` over 3-min stress + 30-min benchmarks)** |

- Leaving `tRFC=Auto` (`0`) is optimal for mixed-density kits: MRC assigns `364 tCK` (`260 ns`) to the 12× 4Gb M-die channels and `490 tCK` (`350 ns`) to the 4× 8Gb J-die channels independently.
- **3-minute stress validation on `17-18-18-45 1N`** (`stress-2800-17-18-18`):
  - MLC 60 s Read Integrity (`-X -d0 -R -I -t60`): `320,215 MB/s` (`243.0 ns`), 0 errors
  - MLC 60 s 1:1 Read+Write (`-X -d0 -W5 -t60`): `258,621 MB/s` (`343.6 ns`), 0 errors
  - y-cruncher `VT3` (`64 GiB`, 60 s): Passed (`4.67 × 10^10 bits/s`)
  - EDAC `CE=0 / UE=0`, `dmesg` APEI GHES/MCE = `0`, `VR_HOT_log=0`, `PROCHOT_log=0`.

---

## 3. Three-Stage Benchmark Comparison

- **Stage 0 (`stage0-stock`)**: Stock BIOS defaults — DDR4-2133 `15-15-15-36 1N`, `MWAIT/C6=Off`, `SSC=Auto` (`2194.843 MHz` TSC), `SNC=Off` (2 NUMA nodes), `EPP=balance_performance`, stock voltage.
- **Stage 1 (`stage1-ram-oc`)**: RAM OC only — **DDR4-2800 `17-18-18-45 1N`**, `tRC=60`, `tCWL=16`, `tRFC=Auto (364/490)`, `tREFI=24000`, `Patrol Scrub=Off`, `Throttling Mode=Off`. CPU/BIOS/OS settings unchanged from Stage 0.
- **Stage 2 (`stage2-full-oc-uv`)**: Stage 1 RAM OC + full BIOS recipe (`MWAIT/C6=On`, `SSC=Off` `2200.000 MHz` TSC, `EET=Off`, `APS`, `GPSS=0`, `EPP/EPB=Perf`, `XPT/KTI/XPT Remote/Stale AtoS=On`, `RdCur suppress=Off`, **`SNC2=Enable`** 4 NUMA nodes) + runtime `/usr/local/sbin/imb760-tune.py -85 -85 0x1818 performance` (`EPP=performance`, fixed `2.4 GHz` Mesh, `-85 mV` Core & Mesh FIVR undervolt).

| Benchmark / Metric | Stage 0 (Stock 2133) | Stage 1 (RAM OC 2800) | Stage 2 (Full OC + UV + SNC2) | Stage 2 vs Stage 0 |
| --- | ---: | ---: | ---: | ---: |
| **Idle Wall AC Power** | `205 W` | — | **`158 W`** | **`-47 W (-22.9%)`** |
| **MLC Idle Seq Latency (`-b200000`)** | `66.7 ns` | `57.8 ns` (`-13.3%`) | **`56.1 ns`** | **`-10.6 ns (-15.9%)`** |
| **MLC Idle Random Latency (`-r`)** | `76.5 ns` | **`67.0 ns`** (`-12.4%`) | `69.0 ns` | `-7.5 ns (-9.8%)` |
| **MLC Matrix Local Latency** | `79.7–81.8 ns` | `69.1–70.8 ns` | **`61.1–61.7 ns`** | **`-20.1 ns (-24.6%)`** |
| **MLC Matrix Cross-Socket Latency** | `134.7–136.5 ns` | `123.6–125.1 ns` | **`114.5–117.6 ns`** (near) | **`-20.2 ns (-15.0%)`** |
| **MLC Max BW — ALL Reads (`-X`)** | `241,457 MB/s` | `321,649 MB/s` (`+33.2%`) | **`331,804 MB/s`** (`332,143` loaded) | **`+90.3 GB/s (+37.4%)`** |
| **MLC Max BW — Stream-Triad (`-X`)** | `225,475 MB/s` | `285,410 MB/s` (`+26.6%`) | **`297,704 MB/s`** | **`+72.2 GB/s (+32.0%)`** |
| **MLC Max BW — 1:1 Read-NT Write** | `223,728 MB/s` | `281,248 MB/s` (`+25.7%`) | **`295,534 MB/s`** | **`+71.8 GB/s (+32.1%)`** |
| **MLC Loaded Latency (`-d0 -R -I`)** | `315.2 ns` | **`243.7 ns`** | `244.1 ns` | **`-71.1 ns (-22.6%)`** |
| **7-Zip 1T (`-mmt=1`)** | `4,565 MIPS` (`2.99 GHz`) | `4,628 MIPS` (`+1.4%`) | **`5,243 MIPS`** (`3.60 GHz`) | **`+14.9%`** |
| **7-Zip 36T (`-mmt=36`)** | `125,580 MIPS` | `121,024 MIPS` | **`173,017 MIPS`** | **`+37.8%`** |
| **7-Zip 144T (All Threads)** | `285,054 MIPS` | `294,270 MIPS` (`+3.2%`) | **`321,379 MIPS`** | **`+12.7%`** |
| **Valkey 1T `P=1` SET / GET** | `166.3k / 166.3k RPS` | `166.3k / 166.4k RPS` | **`199.9k / 221.9k RPS`** | **`+20.2% / +33.5%`** |
| **Valkey 1T `P=1` p50 SET / GET** | `0.263 / 0.255 ms` | `0.263 / 0.247 ms` | **`0.223 / 0.215 ms`** | **`-15.2% / -15.7%`** |
| **Valkey 1T `P=16` SET / GET** | `796.5k / 885.3k RPS` | `799.4k / 999.5k RPS` | **`997.0k / 1,140.9k RPS`** | **`+25.2% / +28.9%`** |
| **Valkey 8-IO `P=16` SET / GET** | `940.1k / 1,065.5k RPS` | `795.4k / 1,138.0k RPS` | **`1,139.6k / 1,329.3k RPS`** | **`+21.2% / +24.8%`** |
| **y-cruncher Pi 1B (Compute / Wall)** | `18.67 s / 20.16 s` | **`18.39 s / 20.20 s`** | `19.30 s / 20.66 s`\* | `+3.4%` (SNC2 trade-off\*) |
| **y-cruncher Pi 2.5B (Compute / Wall)** | `51.88 s / 55.06 s` | **`51.48 s / 54.07 s`** | `52.55 s / 55.27 s`\* | `+1.3%` (SNC2 trade-off\*) |
| **Blender 5.3.0 — `monster`** | `558 samples/min` | `555 samples/min` | **`608 samples/min`** | **`+9.0%`** |
| **Blender 5.3.0 — `junkshop`** | `423 samples/min` | `422 samples/min` | **`474 samples/min`** | **`+12.1%`** |
| **Blender 5.3.0 — `classroom`** | `292 samples/min` | `288 samples/min` | **`316 samples/min`** | **`+8.2%`** |
| **Geekbench 6.7.1 CPU URL** | [19562352](https://browser.geekbench.com/v6/cpu/19562352) | [19562619](https://browser.geekbench.com/v6/cpu/19562619) | [19562658](https://browser.geekbench.com/v6/cpu/19562658) | Compare in browser |
| **ECC / APEI MCE / `VR_HOT` / `PROCHOT`** | `0 / 0 / 0 / 0` | `0 / 0 / 0 / 0` | `0 / 0 / 0 / 0` | **100% Clean** |

> \* **SNC2 trade-off on y-cruncher**: Enabling `SNC2` splits each socket into two 27 MiB LLC / 4-channel NUMA clusters (`4 nodes` total), cutting NUMA-local latency by `-24.6%` (`81.8 → 61.7 ns`) and boosting MLC/7-Zip/Valkey/Blender substantially. Single-process whole-machine global FFT workloads like y-cruncher Pi 1B/2.5B incur extra cross-cluster snoop traffic across 4 nodes (efficiency `83.2% → 80.1%`, unaffected by `numactl --interleave=all`). Disable `SNC2` (`SocketMpLinkConfig:0x19=0`) only if optimizing specifically for single-process 144-thread global FFTs.

---

## 4. Reproducible Apply Commands (Final Stage 2 Profile)

### BIOS NVRAM (16-DIMM Mixed Hynix DDR4-2800 + Full CPU/SNC2/Prefetcher Profile)

```bash
cd tools/deno && deno task lab:bios set --reboot --wait --timings \
  SocketMemoryConfig:0x16e=2 \
  SocketMemoryConfig:0xb9=0 \
  SocketMemoryConfig:0xc9=0 \
  SocketMemoryConfig:0xd1=1 \
  SocketMemoryConfig:0xe3=16 \
  SocketMemoryConfig:0xe0=1 \
  SocketMemoryConfig:0xd2=17 \
  SocketMemoryConfig:0xd3=18 \
  SocketMemoryConfig:0xd4=18 \
  SocketMemoryConfig:0xd5=45 \
  SocketMemoryConfig:0xdf=60 \
  SocketMemoryConfig:0xde=16 \
  SocketMemoryConfig:0xe1=24000 \
  SocketMemoryConfig:0x7=0 \
  SocketPowerManagementConfig:0x3a=1 \
  SocketPowerManagementConfig:0x35=1 \
  SocketPowerManagementConfig:0x1ad=0 \
  SocketPowerManagementConfig:0x4f=1 \
  SocketPowerManagementConfig:0x10=1 \
  SocketPowerManagementConfig:0x5=0 \
  SocketPowerManagementConfig:0xf=0 \
  SocketPowerManagementConfig:0x51=1 \
  SocketPowerManagementConfig:0x52=0 \
  PchSetup:0x3f6=255 \
  SocketMpLinkConfig:0x19=2 \
  SocketMpLinkConfig:0x1c=1 \
  SocketMpLinkConfig:0x1d=1 \
  SocketMpLinkConfig:0x1e=1 \
  SocketMpLinkConfig:0x1f=0 \
  SocketMpLinkConfig:0x25=1
```

### Host OS Runtime (On-Demand After Boot)

```bash
sudo modprobe msr && sudo /usr/local/sbin/imb760-tune.py -85 -85 0x1818 performance
```
