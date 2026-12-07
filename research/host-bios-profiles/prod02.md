# `prod02` — Deployed BIOS & Tuning Profile

## 1. Hardware & Firmware Baseline

- **Motherboard**: Axiomtek IMB760 (shared-LAN AMI MegaRAC SP BMC)
- **BIOS**: `IMB760 V1.00; patch 20a32d4` with `606A6` SPI microcode pinned to **`0x0D000280`** (2021-03-31) — required because `0x0D0002B1`/`0x0D000421` hang deterministically at POST `0x79` in AMI SMM RAS on `606A6` ES/QS CPUs (`a5e4f1e`). Linux `intel-microcode` loads `0x0D000421` safely at OS boot.
- **CPUs**: 2× Intel Ice Lake-SP ES stepping `606A6` (38 physical cores/socket = 76 cores total, `Hyper-Threading = Disable`, 270 W PL1 / 324 W PL2, max Uncore/Mesh `2.2 GHz`, max Turbo `3.4 GHz`)
- **Memory (`256 GiB` / `251 GiB` usable, 16×16 GiB 1DPC across 16 channels, 1.20 V VDIMM)**:
  - **12 DIMMs** (`CPU0 A1..H1`, `CPU1 E1..H1`): Hynix `HMA42GR7MFR4N-TF` (2Rx4, 4Gb M-die, DDR4-2133P)
  - **4 DIMMs** (`CPU1 A1..D1`): Hynix `HMA82GR7JJR4N-VK` (1Rx4, 8Gb J-die, DDR4-2666V)
- **PCIe Topology**:
  - `S0 IOU0` (`0000:16`, `x8x8`): 2× NVIDIA GeForce RTX 5060 Ti (`16G` 64-bit BAR each, link speed `Auto`)
  - `S0 IOU1` (`0000:30`, `x8x8`, **`Gen 4`**): 2× AMD Radeon Instinct MI50 32GB (`32G` 64-bit BAR each)
  - `S0 IOU3` (`0000:4a`, `x8x8`, **`Gen 4`**): 2× AMD Radeon Instinct MI50 32GB (`32G` 64-bit BAR each)
  - `S1 IOU0` (`0000:97`, `x4x4x4x4`): 4× Netac NVMe SSD 1TB (Linux `md127` RAID5 `/srv/ml`)
  - `S1 IOU1` (`0000:b0`, `x8x4x4`): reserved bifurcation layout
  - `S1 IOU3` (`0000:e2`, default `x4x4x8`): Mellanox ConnectX-3 Pro (`x8`) + onboard Intel X550 (`x4`)
  - Onboard PCH M.2 (`0000:01`): TEAM `TM8FPD512G` (OS root + `/boot/efi`)
- **Kernel cmdline**: `mitigations=off intel_iommu=on iommu=pt amdgpu.ppfeaturemask=0xffffffff pcie_aspm=off pci=realloc`

> [!IMPORTANT]
> **Cold AC cycle required when toggling `Hyper-Threading [ALL]` on `606A6`**: Changing `SocketProcessorCoreConfig:0x1` (`Enable ↔ Disable`) via warm `AUTO_RESET` hangs in early PEI (`0x9a 0xdc` → `0xaf 0xe0 0xe0`). A single cold AC cycle applies it cleanly; subsequent warm reboots work normally.

---

## 2. Deployed BIOS NVRAM Settings

### 2.1 PCIe Bifurcation, Link Speed, MMIO High & CPU Core

| VarStore:Offset | Field | Value | Meaning / Notes |
| --- | --- | ---: | --- |
| `SocketIioConfig:0x117` | S0 IOU0 (`0000:16`) | `3` | `x8x8` (2× NVIDIA RTX 5060 Ti) |
| `SocketIioConfig:0x11b` | S0 IOU1 (`0000:30`) | `3` | `x8x8` (2× AMD MI50 32GB) |
| `SocketIioConfig:0x123` | S0 IOU3 (`0000:4a`) | `3` | `x8x8` (2× AMD MI50 32GB) |
| `SocketIioConfig:0x118` | S1 IOU0 (`0000:97`) | `0` | `x4x4x4x4` (4× Netac NVMe RAID5) |
| `SocketIioConfig:0x11c` | S1 IOU1 (`0000:b0`) | `2` | `x8x4x4` |
| `SocketIioConfig:0x50d` | Port 2A Link Speed | `4` | `Gen 4 (16 GT/s)` (MI50) |
| `SocketIioConfig:0x50f` | Port 2C Link Speed | `4` | `Gen 4 (16 GT/s)` (MI50) |
| `SocketIioConfig:0x515` | Port 4A Link Speed | `4` | `Gen 4 (16 GT/s)` (MI50) |
| `SocketIioConfig:0x517` | Port 4C Link Speed | `4` | `Gen 4 (16 GT/s)` (MI50) |
| `SocketCommonRcConfig:0x0` | MMIO High Base | `7` | `1T` (`0x10000000000`) |
| `SocketCommonRcConfig:0x4` | MMIO High Granularity Size | `4` | `256G` per stack (fits 4× 32G + 2× 16G BARs) |
| `SocketProcessorCoreConfig:0x1` | Hyper-Threading [ALL] | `1` | `Disable` (`76` threads = 2×38 physical cores) |

### 2.2 CPU Power Management, Clocking & Uncore Prefetchers (`SNC2` Off)

| VarStore:Offset | Field | Value | Verified Effect |
| --- | --- | ---: | --- |
| `SocketPowerManagementConfig:0x3a` | Enable Monitor MWAIT | `1` | Enables `intel_idle` |
| `SocketPowerManagementConfig:0x35` | CPU C6 report | `1` | Exposes `POLL / C1 / C1E / C6`, unlocks upper turbo bins |
| `SocketPowerManagementConfig:0x1ad` | Package RAPL Limit CSR Lock | `0` | Leaves PCU RAPL CSR unlocked |
| `SocketPowerManagementConfig:0x4f` | Energy Efficient Turbo | `1` | `Disable` (no EET downclocking) |
| `SocketPowerManagementConfig:0x10` | APS rocketing | `1` | `Enable` |
| `SocketPowerManagementConfig:0x5` | GPSS timer | `0` | `0 us` P-state ramp hysteresis |
| `SocketPowerManagementConfig:0xf` | EPP profile | `0` | `Performance` (OS resets at boot; see section 3) |
| `SocketPowerManagementConfig:0x51` | Power Performance Tuning | `1` | `BIOS Controls EPB` (`MSR 0x1FC = 0x1e00ac0059`) |
| `SocketPowerManagementConfig:0x52` | ENERGY_PERF_BIAS_CFG mode | `0` | `Performance` |
| `PchSetup:0x3f6` | Pcie Pll SSC | `255` | `Disable` → exact `100.000 MHz` BCLK (`TSC 2199.999 MHz`) |
| `SocketMpLinkConfig:0x1c` | XPT Prefetch | `1` | `Enable` |
| `SocketMpLinkConfig:0x1d` | KTI Prefetch | `1` | `Enable` |
| `SocketMpLinkConfig:0x1e` | XPT Remote Prefetch | `1` | `Enable` |
| `SocketMpLinkConfig:0x1f` | RdCur for XPT Prefetch | `0` | `Disable` (clears suppression bit) |
| `SocketMpLinkConfig:0x25` | Stale AtoS | `1` | `Enable` |

*(Intentionally omitted: `SocketMpLinkConfig:0x19` (`SNC2`) left at stock `0` = 2 NUMA nodes; no FIVR undervolt.)*

### 2.3 Chassis Fan Control (`NCT7802Y` + `NCT7802YSEC`)

| VarStore:Offset | Field | Value | Meaning / Notes |
| --- | --- | ---: | --- |
| `Setup:0x29` | Fan1 Manual PWM (`nct7802@28`) | `140` | Static manual PWM (~2550 RPM vs 4000 RPM at 255) |
| `Setup:0x32` | Fan2 Manual PWM (`nct7802@28`) | `140` | Static manual PWM (~2550 RPM) |
| `Setup:0x3b` | Fan3 Manual PWM (`nct7802@28`) | `140` | Static manual PWM (~2540 RPM) |
| `Setup:0x4b` | Fan4 Manual PWM (`nct7802@2f`) | `140` | Static manual PWM |
| `Setup:0x54` | Fan5 Manual PWM (`nct7802@2f`) | `140` | Static manual PWM (~2240 RPM) |
| `Setup:0x5d` | Fan6 Manual PWM (`nct7802@2f`) | `140` | Static manual PWM (~2340 RPM) |

*(Modes `Setup:0x44..0x46` and `Setup:0x66..0x68` remain `0 = FAN MANUALCONTROL`; CPU fans `Setup:0x72/0x81` remain `1 = Auto (duty cycle)`.)*

### 2.4 Memory Overclock (16-DIMM Mixed Hynix DDR4-2800)

Matches the verified 16-DIMM profile from [`../full-platform-benchmark/README.md`](../full-platform-benchmark/README.md):

| VarStore:Offset | Field | Value | Verified Live IMC (`lab:timings`) |
| --- | --- | ---: | --- |
| `SocketMemoryConfig:0x16e` | Enforce POR | `2` | `Disable` |
| `SocketMemoryConfig:0xb9` | Attempt Fast Boot | `0` | `Disable` |
| `SocketMemoryConfig:0xc9` | Throttling Mode | `0` | `Disable` (avoids Whitley MRC `CLTT` 34 GB/s throttle bug on non-POR `2800`) |
| `SocketMemoryConfig:0xd1` | XMP Profile | `1` | `Manual` |
| `SocketMemoryConfig:0xe3` | Memory Frequency | `16` | **`DDR4-2800`** (`1400 MHz`, `28×100`) across all 16 channels |
| `SocketMemoryConfig:0xe0` | Command Timing | `1` | `1N` |
| `SocketMemoryConfig:0xd2` | CAS Latency (`tCL`) | `17` | `17` |
| `SocketMemoryConfig:0xd3` | `tRP` | `18` | `18` |
| `SocketMemoryConfig:0xd4` | `tRCD` | `18` | `18` |
| `SocketMemoryConfig:0xd5` | `tRAS` | `45` | `45` |
| `SocketMemoryConfig:0xde` | `tCWL` | `16` | `16` |
| `SocketMemoryConfig:0xdf` | `tRC` | `60` | `60` |
| `SocketMemoryConfig:0xd7` | `tRFC` | `0` (`Auto`) | **`364` (260 ns)** on 12× M-die; **`490` (350 ns)** on 4× J-die |
| `SocketMemoryConfig:0xe1` | Refresh Rate (`tREFI`) | `24000` | `24000` (`17.14 µs`) |
| `SocketMemoryConfig:0x7` | Patrol Scrub | `0` | `Disabled` |
| `SocketMemoryConfig:0xd6/0xd9..0xdd` | Secondary timings | `0` (`Auto`) | `tWR=22, tRTP=11, tRRD_S=5/6, tRRD_L=7/8, tFAW=17, tWTR_L=11` |

**Stress verification on `prod02` (`251 GiB` usable, 76 cores)**:
- `stress-ng --stream 76 --stream-l3-size 64M --timeout 45s`: **~285 GB/s** aggregate read+write, 76/76 passed.
- `stress-ng --vm 32 --vm-bytes 32G --vm-method flip --verify --timeout 30s`: 67.0M bogo ops, 32/32 passed.
- **EDAC (`mc0..mc7`)**: `0 CE / 0 UE`; **`dmesg` APEI GHES DRAM/MCE**: `0`; `MSR 0x64F`: `VR_HOT_log=0`, `PROCHOT_log=0`; peak CPU temps `46 / 55 °C`.

### 2.5 Reproducible Full `lab:bios set` Command

```bash
cd tools/deno && deno task lab:bios --profile prod02-megaracsp set --reboot --wait --timings \
  SocketIioConfig:0x117=3 \
  SocketIioConfig:0x11b=3 \
  SocketIioConfig:0x123=3 \
  SocketIioConfig:0x118=0 \
  SocketIioConfig:0x11c=2 \
  SocketIioConfig:0x50d=4 \
  SocketIioConfig:0x50f=4 \
  SocketIioConfig:0x515=4 \
  SocketIioConfig:0x517=4 \
  SocketCommonRcConfig:0x0=7 \
  SocketCommonRcConfig:0x4=4 \
  SocketProcessorCoreConfig:0x1=1 \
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
  SocketMpLinkConfig:0x1c=1 \
  SocketMpLinkConfig:0x1d=1 \
  SocketMpLinkConfig:0x1e=1 \
  SocketMpLinkConfig:0x1f=0 \
  SocketMpLinkConfig:0x25=1 \
  Setup:0x29=140 Setup:0x32=140 Setup:0x3b=140 \
  Setup:0x4b=140 Setup:0x54=140 Setup:0x5d=140 \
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
  SocketMemoryConfig:0xd6=0 \
  SocketMemoryConfig:0xd7=0 \
  SocketMemoryConfig:0xd9=0 \
  SocketMemoryConfig:0xda=0 \
  SocketMemoryConfig:0xdb=0 \
  SocketMemoryConfig:0xdc=0 \
  SocketMemoryConfig:0xdd=0 \
  SocketMemoryConfig:0xde=16 \
  SocketMemoryConfig:0xdf=60 \
  SocketMemoryConfig:0xe1=24000 \
  SocketMemoryConfig:0x7=0
```

*(When provisioning from factory defaults, apply `SocketProcessorCoreConfig:0x1=1` in its own pass followed by a cold AC cycle if `AUTO_RESET` stalls.)*

---

## 3. Host OS Runtime Tuning (`systemd` Unit Installed, Disabled by Default)

### 3.1 Per-Socket `606A6` FIVR Undervolt Characterization (`MSR 0x150`)

Both `606A6` sockets have `OC_LOCK = 0` (`MSR 0x194 = 0x0`). Stock `1T 3.4 GHz` VID and isolated per-socket cliffs (testing all 38 cores in `3.4 GHz` C6-wakeup bursts + `38T INT` + `38T AVX-512` at Mesh `-40 mV`):

| Rail | Stock `1T 3.4 GHz` VID | Highest Clean Step | Hard-Freeze Cliff | Deployed Daily Offset | Margin to Cliff |
| --- | --- | ---: | ---: | ---: | ---: |
| **Socket 0 Core** (`cpu 0..37`) | `1022.5–1039.9 mV` (avg `1036.6`, spread `17.5 mV`) | `-130 mV` | `-140 mV` | **`-100 mV`** (`-99.6 mV`) | **`+40 mV`** |
| **Socket 1 Core** (`cpu 38..75`) | `1047.5–1092.4 mV` (avg `1077.8`, spread `44.9 mV`) | `-120 mV` | `-130 mV` | **`-90 mV`** (`-89.8 mV`) | **`+40 mV`** |
| **Socket 0 & 1 Mesh** (`Domain 2`) | Fixed `2.2 GHz` (`MSR 0x620=0x1818`) | `-100 mV` (`STREAM 76`) | `< -100 mV` | **`-75 mV`** (`-75.2 mV`) | **`≥ +25 mV`** |

### 3.2 Dual-Socket Load Comparison (`0 mV` Stock vs `-100 / -90 / -75 mV` Daily)

| Workload (All 76 Physical Cores) | Stock (`0 mV`, Mesh `2.2 GHz`) | Daily UV (`-100 / -90 / -75 mV`) | Power Delta |
| --- | --- | --- | ---: |
| **76T INT (`3.0 GHz`)** | `235.8 / 251.7 W` (`487.5 W`, `0.970 / 1.012 V`) | **`190.2 / 208.0 W`** (`398.2 W`, `0.867 / 0.920 V`) | **`-89.3 W`** |
| **76T AVX2 (`3.0 GHz`)** | `202.7 / 218.3 W` (`421.0 W`, `0.967 / 1.012 V`) | **`174.0 / 189.1 W`** (`363.1 W`, `0.867 / 0.917 V`) | **`-57.9 W`** |
| **76T AVX-512 (`2.9 GHz`)** | `220.2 / 234.8 W` (`455.0 W`, `0.965 / 0.997 V`) | **`190.1 / 205.9 W`** (`396.0 W`, `0.865 / 0.907 V`) | **`-59.0 W`** |
| **Validation** | — | 76C `3.4 GHz` C6 bursts + 76T INT/AVX2/AVX-512 + 20s `STREAM 76` + 20s `VM 32G --verify`; `0 MCE / 0 EDAC CE / 0 VR_HOT / 0 PROCHOT`, peak `43 / 50 °C` | 100% Clean |

### 3.3 Installed Script & `systemd` Unit

- `/usr/local/sbin/imb760-tune.py`: sets `energy_performance_preference = performance` across all 76 CPUs (keeping `scaling_governor = powersave` and `C6`), writes per-socket Core (`-100 mV` S0 / `-90 mV` S1) and Mesh (`-75 mV`) FIVR offsets via `MSR 0x150`, and pins Mesh via `MSR 0x620 = 0x1818` (`2.2 GHz` ceiling on `606A6`).
- `/etc/systemd/system/imb760-tune.service`: tested live via `systemctl restart` and verified with `MSR 0x150 cmd 0x10` readback; left **`disabled`** until enabled manually after verifying a clean reboot:

```bash
# Enable after verifying a clean reboot:
sudo systemctl enable imb760-tune.service

# Revert live without reboot:
sudo /usr/local/sbin/imb760-tune.py 0 0 0 0x0818 balance_performance
```

---

## 4. Operational Notes

- **`0000:30:04.0` (MI50 Gen 4)**: Observed corrected PCIe Physical Layer Receiver Errors (`AER 0x00000001`) during boot after forcing `Gen 4`; monitor under sustained GPU load and back down `SocketIioConfig:0x50f=3` (`Gen 3`) if AER count climbs.
