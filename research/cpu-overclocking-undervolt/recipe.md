# Production Tuning Recipe (BIOS NVRAM + Host OS Runtime)

Consolidated, verified recipe of every tuning change that delivered measurable performance, latency, or efficiency gains on **Axiomtek IMB760 / Dual Ice Lake-SP ES `606A5`** — strictly separated into **BIOS (one-time persistent NVRAM)** vs **Host OS (runtime / boot script)**.

Dead knobs (`Platform` OC menu, `AMP Prefetch` `#GP` on `606A5`, non-propagated BIOS `Uncore Freq`) and already-optimal stock settings (PCIe `MPS`/`MRRS`) are intentionally omitted.

Back to overview: [`README.md`](README.md).

---

## Part 1 — BIOS NVRAM (Persistent, Set Once via `lab:bios set`)

### 1A. Universal CPU / Power / Clocking / Prefetcher Profile (Safe 1:1 Transfer)

Applies to any IMB760 dual-socket Ice Lake-SP host regardless of DIMM count:

```bash
cd tools/deno && deno task lab:bios set --reboot --wait \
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
  SocketMpLinkConfig:0x25=1
```

| Group | Setting (`VarStore:Offset=Val`) | Measured Impact |
| --- | --- | --- |
| **C-states & Turbo Unlock** | `SocketPowerManagementConfig:0x3a=1` (`MWAIT`), `0x35=1` (`C6`) | Unlocks `3.60 GHz` turbo (`+20%` ≤18C/socket) & cuts AC idle **`306 W → 121 W` (`-60%`)** |
| **Exact BCLK** | `PchSetup:0x3f6=255` (`Pcie Pll SSC = Disable`) | Restores exact **`100.000 MHz`** BCLK (`+0.24%` across all clocks) |
| **HWP & Ramp Latency** | `0x4f=1` (`EET=Off`), `0x10=1` (`APS rocketing`), `0x5=0` (`GPSS=0 us`), `0xf=0` (`EPP=Perf`), `0x51=1` (`BIOS EPB`), `0x52=0` (`EPB=Perf`) | Holds Mesh ready at `2.0–2.2 GHz` (`+2 W`/socket), `+23..+68%` 1T strided BW |
| **RAPL CSR Unlock** | `0x1ad=0` (`Package RAPL Limit CSR Lock = Off`) | Leaves `7f:1e.0`/`ff:1e.0 +0xec` unlocked for OS telemetry/tuning |
| **Uncore / UPI Prefetchers** | `SocketMpLinkConfig:0x1c=1` (`XPT`), `0x1d=1` (`KTI`), `0x1e=1` (`XPT Remote`), **`0x1f=0` (`RdCur suppress=Off`)**, `0x25=1` (`Stale AtoS`) | Local DRAM latency **`54.2 → 47.8 ns` (`-11.8%`)**, random `66.3 → 60.1 ns`, cross-socket **`-15.9..-19.1 ns`**, `1:1 R-W +214 MB/s`, `0 W` idle overhead |

### 1B. Host-Specific Optional BIOS Additions

- **16-DIMM (8-channel/socket) production host — enable `SNC2`**:
  ```bash
  SocketMpLinkConfig:0x19=2   # Enable SNC2 (2 NUMA clusters per socket, 4 channels each; -5..8 ns local latency)
  ```
- **Passive 4×M.2 PCIe x16 adapter in Slot 4 (CPU0 `IOU0`)**:
  ```bash
  SocketIioConfig:0x117=0     # x4x4x4x4 bifurcation (stock Auto already negotiates 512B/256B MPS + 4096B MRRS)
  ```
- **DDR4 Overclocking (do NOT blindly copy timings across different DIMM kits)**:
  - See [`../ddr4-overclocking-tuning/README.md`](../ddr4-overclocking-tuning/README.md). On a 16-DIMM host, re-verify stability with both EDAC sysfs **and** `dmesg` APEI GHES (`corrected error` / `hardware error`).

---

## Part 2 — Host OS Runtime (Apply at Boot or On-Demand)

Three high-impact settings **cannot** be persisted in BIOS alone:

1. **Linux HWP `EPP = performance` (while keeping `powersave` governor + C6)**
   - **Why OS-side**: `intel_pstate` overwrites BIOS `EPP=0` back to `balance_performance` (`0x80`) on every Linux boot.
   - **Gain**: **`3.05×` faster C6 wake-up bursts** (`7552 → 2479 us`), **`2.59×` faster hot bursts**, **`+49..+102%` 1T strided BW**, **`15.6×` lower NVMe `slat max` spikes** (`3134 → 201 us`), at **`0.0 W` extra idle power**.
2. **Fixed `2.4 GHz` Mesh (`MSR 0x620 = 0x1818`)**
   - **Why OS-side**: BIOS `SocketPowerManagementConfig:0x1/0x2` does not write `MSR 0x620` at POST.
   - **Gain**: Eliminates uncore frequency ramp lag; costs only `+2 W`/socket at idle (net `0 W` when combined with undervolt).
3. **FIVR Undervolt (`MSR 0x150`: `-85 mV` Core `cpu0..71`, `-85 mV` Mesh `cpu0, cpu36`)**
   - **Why OS-side**: Zero BIOS modules touch `MSR 0x150` (`Platform` OC menu is dead VFR).
   - **Gain**: Unlocks full **`2.60 GHz` 72T AVX-512 + `2.40 GHz` Mesh** (`+5.5%` score) while cutting full-load CPU draw by **`40–70 W`** (cuts VRM MOSFET heat significantly).
   - **Per-CPU caution**: On a *different* pair of `606A5` CPUs, test `-40 → -60 → -85 mV` manually first before enabling auto-apply at boot!

### Ready-to-Use Apply Script (`/usr/local/sbin/imb760-tune.py`)

```python
#!/usr/bin/env python3
"""Apply verified IMB760 runtime tuning: EPP=performance, Fixed Mesh 2.4GHz, FIVR undervolt."""
import glob, os, struct, sys, time

CORE_MV = int(sys.argv[1]) if len(sys.argv) > 1 else -85
MESH_MV = int(sys.argv[2]) if len(sys.argv) > 2 else -85
UNCORE_MSR = int(sys.argv[3], 16) if len(sys.argv) > 3 else 0x1818
EPP_MODE = sys.argv[4] if len(sys.argv) > 4 else "performance"

# 1. HWP EPP (keep scaling_governor=powersave so C6 low idle stays intact)
for path in glob.glob("/sys/devices/system/cpu/cpu*/cpufreq/energy_performance_preference"):
    with open(path, "w") as f:
        f.write(EPP_MODE + "\n")

# Detect physical core IDs (unique per core) and one representative CPU per socket
sockets = {}
phys_cores = []
seen_core = set()
for cpu_dir in sorted(glob.glob("/sys/devices/system/cpu/cpu[0-9]*"), key=lambda p: int(p.rsplit("cpu", 1)[1])):
    cpu = int(cpu_dir.rsplit("cpu", 1)[1])
    pkg = int(open(f"{cpu_dir}/topology/physical_package_id").read())
    core = int(open(f"{cpu_dir}/topology/core_id").read())
    sockets.setdefault(pkg, cpu)
    if (pkg, core) not in seen_core:
        seen_core.add((pkg, core))
        phys_cores.append(cpu)

def oc_offset(cpu: int, domain: int, mv: int) -> None:
    enc = (int(round(mv * 1.024)) & 0x7FF) << 21
    val = (1 << 63) | (domain << 40) | (0x11 << 32) | enc
    fd = os.open(f"/dev/cpu/{cpu}/msr", os.O_RDWR)
    try:
        os.pwrite(fd, struct.pack("<Q", val), 0x150)
        for _ in range(100):
            if (struct.unpack("<Q", os.pread(fd, 8, 0x150))[0] & (1 << 63)) == 0:
                break
            time.sleep(0.0005)
    finally:
        os.close(fd)

# 2. Per-core IA undervolt (Domain 0)
for c in phys_cores:
    oc_offset(c, 0, CORE_MV)

# 3. Per-socket Mesh undervolt (Domain 2) + Fixed Mesh ratio (MSR 0x620)
for pkg, cpu in sorted(sockets.items()):
    oc_offset(cpu, 2, MESH_MV)
    fd = os.open(f"/dev/cpu/{cpu}/msr", os.O_WRONLY)
    try:
        os.pwrite(fd, struct.pack("<Q", UNCORE_MSR), 0x620)
    finally:
        os.close(fd)

print(f"Applied EPP={EPP_MODE}, Core={CORE_MV}mV ({len(phys_cores)} cores), Mesh={MESH_MV}mV, MSR_0x620=0x{UNCORE_MSR:04x}")
```

### Optional `systemd` Oneshot Unit (Install Only After Per-Host Validation)

```ini
# /etc/systemd/system/imb760-tune.service
[Unit]
Description=Apply IMB760 HWP EPP, Fixed Mesh 2.4GHz, and FIVR Undervolt
After=multi-user.target

[Service]
Type=oneshot
ExecStartPre=/sbin/modprobe msr
ExecStart=/usr/bin/python3 /usr/local/sbin/imb760-tune.py -85 -85 0x1818 performance
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
```

*(Pass `0 0 0x0818 balance_performance` to revert cleanly at any time.)*

### Recommended Kernel Cmdline & Workload Placement

- **GRUB (`GRUB_CMDLINE_LINUX_DEFAULT`)**: keep `intel_iommu=on iommu=pt pcie_aspm=off` (add `mitigations=off` only if your threat model allows it).
- **NUMA / Core Affinity**:
  - Pin heavy NVMe/NIC I/O workers to the **local NUMA node** of the PCIe slot (avoids `-14.5%` cross-UPI DMA penalty).
  - For ≤36-thread latency-sensitive jobs, pinning to `18+18` cores across both sockets holds the **`3.60 GHz` turbo bin** instead of dropping to `3.00 GHz`.

---

## Part 3 — Post-Apply Verification One-Liner

Run after boot/apply to confirm every hardware register, VRM watchdog (`MSR 0x64F`), and ECC/MCE cleanliness:

```bash
sudo modprobe msr && sudo python3 -c '
import os, struct
epp = open("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference").read().strip()
gov = open("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor").read().strip()
print(f"governor={gov} epp={epp}")
for s, c in [(0, 0), (1, 36)]:
    fd = os.open(f"/dev/cpu/{c}/msr", os.O_RDONLY)
    r = lambda m: struct.unpack("<Q", os.pread(fd, 8, m))[0]
    v64f = r(0x64f)
    print(f"CPU{s}: 0x1fc=0x{r(0x1fc):x} 0x620=0x{r(0x620):04x} 0x774=0x{r(0x774):08x} "
          f"| 0x64f VR_HOT_log={(v64f>>22)&1} VR_TDC_log={(v64f>>23)&1} PROCHOT_log={(v64f>>16)&1}")
    os.close(fd)
' && sudo dmesg | grep -iE "Refined TSC|hardware error|mce:|corrected error" | tail -n 10
```

Expected healthy signature:
- `Refined TSC clocksource calibration: 2200.000 MHz` (`100.000 MHz` BCLK)
- `governor=powersave epp=performance`, `0x1fc=0x1e00ac0059`, `0x620=0x1818`, `0x774=0x00002408`
- `VR_HOT_log=0`, `PROCHOT_log=0`, and zero APEI/MCE lines in `dmesg`.
