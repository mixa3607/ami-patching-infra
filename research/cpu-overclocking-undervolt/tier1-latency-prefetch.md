# Tier 1 Tuning: Turbo Ramp Hysteresis (GPSS/EPP/EPB) & Uncore Prefetchers (XPT/KTI/Stale AtoS)

Controlled two-stage A/B characterization on Axiomtek IMB760 (Dual Ice Lake-SP ES `606A5`, DDR4-3000 `18-19-19-48 1N`, `tRFC=320`, `tREFI=24000`, `MWAIT/C6=On`, `SSC=Off`) isolating:
1. **Pass 1 (Frequency Ramp & HWP Bias)**: `GPSS timer`, `EPP profile`, `Power Performance Tuning` (`BIOS Controls EPB`), and Linux `energy_performance_preference`.
2. **Pass 2 (Cache, XPT, KTI & Directory Prefetchers)**: `XPT Prefetch`, `KTI Prefetch`, `XPT Remote Prefetch`, `RdCur for XPT Prefetch`, `Stale AtoS`, and `AMP Prefetch`.

Back to overview: [`README.md`](README.md).

## 1. Applied BIOS NVRAM Changes (`overall=0x0`)

### Pass 1 — Frequency Ramp & HWP/EPB

```bash
cd tools/deno && deno task lab:bios set --reboot --wait \
  SocketPowerManagementConfig:0x5=0 \
  SocketPowerManagementConfig:0xf=0 \
  SocketPowerManagementConfig:0x51=1 \
  SocketPowerManagementConfig:0x52=0
```

| VarStore:Offset | Setting | Change | Verified Hardware Effect |
| --- | --- | --- | --- |
| `SocketPowerManagementConfig:0x5` | `GPSS timer` | `50 (500 us) → 0 (0 us)` | Removes P-state change hysteresis window |
| `SocketPowerManagementConfig:0xf` | `EPP profile` | `128 → 0 (Performance)` | Stored cleanly; note Linux `intel_pstate` overwrites `MSR 0x774[31:24]` back to `0x80` (`balance_performance`) at boot unless set to `performance` in OS |
| `SocketPowerManagementConfig:0x51` | `Power Performance Tuning` | `0 (OS) → 1 (BIOS Controls EPB)` | Sets `MSR 0x1FC[34] = 1` (`0x1a00ac0059 → 0x1e00ac0059`) |
| `SocketPowerManagementConfig:0x52` | `ENERGY_PERF_BIAS_CFG mode` | `7 → 0 (Performance)` | Holds idle Mesh ready at `2.0–2.2 GHz` (`MSR 0x621 = 0x14..0x16` vs `0x08`) for only `+2 W`/socket |

### Pass 2 — Cache / XPT / KTI / Directory Prefetchers

```bash
cd tools/deno && deno task lab:bios set --reboot --wait \
  SocketProcessorCoreConfig:0x142=1 \
  SocketMpLinkConfig:0x1c=1 \
  SocketMpLinkConfig:0x1d=1 \
  SocketMpLinkConfig:0x1e=1 \
  SocketMpLinkConfig:0x1f=0 \
  SocketMpLinkConfig:0x25=1
```

| VarStore:Offset | Setting | Change | Verified Hardware Effect |
| --- | --- | --- | --- |
| `SocketProcessorCoreConfig:0x142` | `AMP Prefetch` (`MSR 0x1A4[4]`) | `0 → 1` | No-op on `606A5` ES (`MSR 0x1A4` remains `0x0`; direct write of `0x10` raises `#GP` / `EIO` — bits `0..3` L1/L2 prefetchers are already enabled) |
| `SocketMpLinkConfig:0x1c` | `XPT Prefetch` | `2 (Auto) → 1 (Enable)` | Forces local CHA→IMC speculative DRAM read ahead of LLC miss resolution |
| `SocketMpLinkConfig:0x1d` | `KTI Prefetch` | `2 (Auto) → 1 (Enable)` | Forces cross-socket UPI/KTI speculative prefetch |
| `SocketMpLinkConfig:0x1e` | `XPT Remote Prefetch` | `2 (Auto) → 1 (Enable)` | Enables remote-socket XPT prefetching |
| `SocketMpLinkConfig:0x1f` | `RdCur for XPT Prefetch` | `2 (Auto) → 0 (Disable)` | **Crucial IFR polarity**: `Enable` *sets* `suppress_mem_rd_prefetch_rdcur`; setting `0 (Disable)` clears the suppression bit |
| `SocketMpLinkConfig:0x25` | `Stale AtoS` | `2 (Auto) → 1 (Enable)` | Directory optimization; improved both latency and `1:1 Reads-Writes` (`+214 MB/s`) with zero write regression |

> **Benchmarking hygiene note**: On Ubuntu 24.04, `transparent_hugepage/enabled` resets to `[madvise]` after reboot, adding `~9–10 ns` of 4 KiB page-walk overhead to 200 MiB `mlc --idle_latency` buffers. All A/B latency comparisons below were measured deterministically with `transparent_hugepage/enabled = always` (`-c0 -j0 -b200000`) and restored to `madvise` afterward.

## 2. Pass 1 Results — C6 Burst Ramp & Single-Thread Memory Stride

Test: pinned `cpu 2` (`socket 0`), sleeping `12–15 ms` into `C6` between bursts (`100k / 400k / 1.5M` dependent 64-bit multiplies) plus 4-stream strided reads over `256 MiB` (`>> 54 MiB` LLC):

| Metric | Baseline (`GPSS=500us`, `OS EPB=6`, `EPP=128`) | Pass 1 BIOS only (`GPSS=0`, `BIOS EPB=0`, Linux `EPP=128`) | Pass 1 BIOS + Linux `EPP=performance` (`powersave` + C6 kept!) | Delta vs Baseline |
| --- | ---: | ---: | ---: | --- |
| **Idle Wall AC / RAPL (`P0 / P1`)** | `115 W` (`41.6 / 37.3 W`) | `125 W` (`43.6 / 39.5 W`) | **`43.7 / 39.5 W`** | **`+0 W` for Linux `EPP=0`!** (`+2 W`/socket from BIOS EPB keeping Mesh at 2.1 GHz) |
| **`hot_ref` (200k iters, p50)** | `575.3 us` | `727.3 us` | **`222.2 us`** (`p90=223.7 us`) | **`2.59×` faster** (locked `3.60 GHz`, zero jitter) |
| **`c6_400k` wake burst (p50)** | `2022.8 us` | `2021.2 us` | **`1205.8 us`** | **`1.68×` faster** |
| **`c6_1.5M` wake burst (p50)** | `7551.6 us` (stuck `800 MHz`) | `7550.0 us` | **`2479.1 us`** | **`3.05×` faster** |
| **1T Stride `64 B` (seq)** | `10.61 GB/s` | `13.04 GB/s` (`+22.9%`) | **`15.80 GB/s`** | **`+48.9%`** |
| **1T Stride `192 B` (3-line)** | `8.48 GB/s` | `11.86 GB/s` (`+39.9%`) | **`13.55 GB/s`** | **`+59.8%`** |
| **1T Stride `320 B` (5-line)** | `7.95 GB/s` | `12.29 GB/s` (`+54.6%`) | **`12.65 GB/s`** | **`+59.1%`** |
| **1T Stride `512 B` (8-line)** | `4.98 GB/s` | `8.39 GB/s` (`+68.5%`) | **`10.08 GB/s`** | **`+102.4%` (2.0×)** |
| **1T Stride `1024 B` (16-line)** | `4.78 GB/s` | `8.05 GB/s` (`+68.4%`) | **`9.61 GB/s`** | **`+101.0%` (2.0×)** |

> **Key takeaway on EPP**: Linux `intel_pstate` resets `MSR 0x774` EPP to `balance_performance` (`0x80`) on every boot regardless of BIOS `EPP profile = 0`. Setting `energy_performance_preference = performance` in Linux **while keeping `scaling_governor = powersave` (and C6)** eliminates the 800 MHz burst stall (`3.05×` faster wake-up) at **`0.0 W` extra idle power**.

## 3. Pass 2 Results — DRAM Latency & Cross-Socket UPI Matrix (`THP=always`, `EPP=performance`)

Identical DDR4-3000 `18-19-19-48 1N` (`tRFC=320`, `tREFI=24000`), verified `0 EDAC CE / 0 UE / 0 MCE`:

| Metric (Intel MLC v3.12) | Pass 1 (`XPT/KTI/RdCur/StaleAtoS = Auto`) | **Pass 2 (`XPT/KTI/XPT Remote/StaleAtoS = Enable`, `RdCur suppress = Disable`)** | Delta |
| --- | ---: | ---: | --- |
| **Idle Wall AC / RAPL (`P0 / P1`)** | `125 W` (`43.6 / 39.5 W`) | **`121 W` (`43.2 / 39.2 W`)** | **`0 W` overhead** |
| **Local `idle_latency` (seq `-c0 -j0 -b200000`)** | `54.2 ns` (`119.2` base clks) | **`47.8 ns` (`105.2` base clks)** | **`-6.4 ns` (`-11.8%`)** |
| **Local `idle_latency` (random `-r`)** | `66.3 ns` (`145.9` base clks) | **`60.1 ns` (`132.2` base clks)** | **`-6.2 ns` (`-9.4%`)** |
| **`latency_matrix` Node `0 → 0`** | `65.9 ns` | **`56.8 ns`** | **`-9.1 ns` (`-13.8%`)** |
| **`latency_matrix` Node `1 → 1`** | `70.2 ns` | **`65.4 ns`** | **`-4.8 ns` (`-6.8%`)** |
| **`latency_matrix` Cross-Socket `0 → 1`** | `133.8 ns` | **`117.9 ns`** | **`-15.9 ns` (`-11.9%`)** |
| **`latency_matrix` Cross-Socket `1 → 0`** | `130.7 ns` | **`111.6 ns`** | **`-19.1 ns` (`-14.6%`)** |
| **Peak `ALL Reads` (`-X`)** | `44,321.3 MB/s` | **`44,348.8 MB/s`** | `+27.5 MB/s` |
| **Peak `3:1 Reads-Writes` (`-X`)** | `40,547.2 MB/s` | **`40,627.3 MB/s`** | **`+80.1 MB/s`** |
| **Peak `2:1 Reads-Writes` (`-X`)** | `39,813.8 MB/s` | `39,753.1 MB/s` | `-60.7 MB/s` (noise) |
| **Peak `1:1 Reads-Writes` (`-X`)** | `38,951.0 MB/s` | **`39,164.6 MB/s`** | **`+213.6 MB/s`** |
| **Peak `Stream-triad` (`-X`)** | `40,581.8 MB/s` | **`40,607.8 MB/s`** | `+26.0 MB/s` |
| **Peak `All NT writes` (`-X`)** | `34,893.1 MB/s` | **`34,915.9 MB/s`** | `+22.8 MB/s` |

## 4. PCIe `MaxPayloadSize` / `MRRS` Audit & 4× NVMe Gen4 Verification (Slot 4 / CPU0 `IOU0`)

Verified live with a passive 4×M.2 adapter in **Slot 4** (`Socket1 Configuration` / CPU0 `IOU0`, `SocketIioConfig:0x117 = 0` `x4x4x4x4`, buses `16:02.0..16:05.0`, `numa_node = 0`) populated with **2× Kingston SNV3S1000G (1 TB)** + **2× Samsung PM9A1 (2 TB)**:

- **PCIe capability & negotiation audit (`lspci -vv`)**:
  - All 4 drives trained at full **PCIe 4.0 x4 (`16 GT/s`)** with `RlxdOrd+`, `ExtTag+`, `NoSnoop+`, `ASPM Disabled`, `iommu=pt`.
  - **Stock BIOS `Auto` already negotiates the hardware maximum on every Root Port**:
    - Kingston SNV3S1000G (`16:02.0 / 16:03.0`): `DevCap 512 B → DevCtl MaxPayload 512 B, MaxReadReq 4096 B`.
    - Samsung PM9A1 (`16:04.0 / 16:05.0`): `DevCap 256 B → DevCtl MaxPayload 256 B, MaxReadReq 4096 B`.
    - Chipset C621A NVMe (`00:1c.0 → 01:00.0`): `DevCap 256 B → DevCtl MaxPayload 256 B, MaxReadReq 4096 B`.
  - The earlier `128 B` observation applied only to integrated uncore endpoints (`00:00.0 VT-d`, `00:00.1 Mesh2PCIe`), not PCIe Root Ports — **no BIOS MPS override is needed**.

- **Read-only `fio` (`--readonly --ioengine=io_uring --direct=1`, 8 s per run, all 4 NVMe simultaneously)**:

| Workload | Affinity / EPP | Aggregate Throughput / IOPS | Avg Latency (`lat`) / Submit Max (`slat max`) |
| --- | --- | ---: | --- |
| **4× NVMe `128k` Seq Read (QD32)** | Local NUMA 0 / `balance_performance` | **`21.3 GB/s`** (`19.8 GiB/s`) | `787 us` / `slat max 3,134 us` |
| **4× NVMe `128k` Seq Read (QD32)** | Local NUMA 0 / **`EPP=performance`** | **`21.4 GB/s`** (`19.9 GiB/s`) | `785 us` / **`slat max 201 us` (`15.6×` lower spike!)** |
| **4× NVMe `128k` Seq Read (QD32)** | Cross-socket NUMA 1 / `EPP=performance` | `18.3 GB/s` (`-14.5%`) | `918 us` (`+133 us` cross-UPI penalty) |
| **4× NVMe `4k` Rand Read (2 jobs × QD64/drive)** | Local NUMA 0 / `balance_performance` | **`2,465k IOPS`** (`10.1 GB/s`) | `207 us` |
| **4× NVMe `4k` Rand Read (2 jobs × QD64/drive)** | Local NUMA 0 / `EPP=performance` | **`2,427k IOPS`** (`9.94 GB/s`) | `210 us` (`22%` fewer context switches) |

## 5. On-Demand Runtime Command for Linux EPP (Manual / Testing Only)

Keep `powersave` governor (preserves C6 low idle) and switch HWP EPP to `performance` (`0x00`):

```bash
for f in /sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference; do
  echo performance | sudo tee "$f" >/dev/null
done
```

Revert back to stock `balance_performance` by replacing `performance` with `balance_performance`.
