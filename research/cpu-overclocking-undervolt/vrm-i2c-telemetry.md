# VRM & Board Telemetry Audit (Host I2C, BMC I2C, PECI, SVID & Load Delta)

Investigation of all I2C/SMBus buses, BMC ADC/PECI/IPMI paths, CPU PCU SVID mailboxes, and analog board thermistors on **Axiomtek IMB760 / Depo DPC627-A** to find real VRM temperature and current telemetry before running sustained high-power loads.

Back to overview: [`README.md`](README.md).

## 1. Verdict (TL;DR)

1. **No PMBus VRM controller is reachable over Host or BMC I2C** (`i2c-0` trunk, all 8 channels of `PCA9548A @ 0x70`, and BMC `i2c-0..8` contain zero VRM controllers).
2. **MegaRAC SP `ipmitool sdr` `CPU1_TEMP` and `SYS2/CPU2_TEMP` are misleadingly named** — under a 25 s ~500 W AVX2 burn (`coretemp` jumping `31 → 52 °C`), both stayed frozen at `38 °C / 36 °C`. They map directly to `nct7802@2f` `temp2` (M.2 zone) and `temp3` (Eth PHY), **not** the CPUs or VRMs.
3. **CPU & DRAM VRMs speak SVID to the CPU PCU** (`UncoreInitPeim` `sub_FFCE8BF4` queries them via PCU B2P Mailbox `7f:1e.1` `cmd 0x04` `GetReg`), **but BIOS locks `BIOS_MAILBOX_INTERFACE` (`0x90`) at `BIOS_RESET_CPL` (`0x94 = 0x00001e1e`)**, blocking OS runtime reads.
4. **Best live VRM safety signals currently available in software**:
   - **Hardware SVID VRM Watchdog (`MSR 0x64F`, `IA32_CORE_PERF_LIMIT_REASONS`)**: bit 6 (active) / bit 22 (sticky log) = **`VR_THERM_ALERT`** (`VR_HOT#` from VRM over SVID); bit 7 / bit 23 = **`VR_TDC`** (VR Thermal Design Current); bit 0 / bit 16 = **`PROCHOT#`**.
   - **Closest PCB thermistor (`nct7802-i2c-0-28` `temp3`, OpenBMC `"MB Temp"`)**: the **only** board thermistor that reacted to CPU/VRM load (`33.1 °C → 38.6 °C`, **`+5.5 °C` in 21 s**, lingering at `36.5 °C` 8 s post-load).
5. **True VRM °C still requires external verification** (IR thermometer / K-type thermocouple / thermal camera on CPU0 & CPU1 VRM MOSFETs/chokes) or testing whether OpenBMC PECI (`aspeed,ast2500-peci`) works where MegaRAC `peciapp` failed.

## 2. Host I2C (`i2c-0`) & `PCA9548A @ 0x70` Mux Audit

Host Linux exposes two adapters:
- `i2c-0`: Intel C621A `SMBus I801` (`00:1f.4`, I/O `0x0780`) — **physically shared** with BMC `/dev/i2c-0`.
- `i2c-1`: `AST i2c bit bus` (VGA DDC only).
- *(Unexposed to `/dev/i2c-*`)*: CPU IMC SMBus controllers `7e:0b.0/1` and `fe:0b.0/1` (`8086:3448`, active TSOD polling for DIMM SPD/thermal sensors).

### Trunk & Mux (`0x70`) Map

`0x70` is an 8-channel `PCA9548A` mux (boot control mask `0x0f`, restored to `0x0f` after probing `ch0..ch7` individually):

| 7-bit Addr | Location | Identification | Notes |
| --- | --- | --- | --- |
| `0x22` | Behind `0x70` (`ch0/2/4/7`) | `PCA9554` / `TCA9554` 8-bit GPIO expander | Regs `0x00=0xff`, `0x01=0xff`, `0x02=0x00`, `0x03=0xff`; `0x06+` NACK |
| `0x28` | Shared trunk | Nuvoton `NCT7802Y` #1 (`nct7802-i2c-0-28`) | OpenBMC labels: `temp1=Outlet2`, `temp2=PCH`, **`temp3=MB Temp`**, `temp4=Outlet1`; `FAN1..3` |
| `0x2f` | Shared trunk | Nuvoton `NCT7802Y` #2 (`nct7802-i2c-0-2f`) | OpenBMC labels: `temp1=Inlet2`, `temp2=M.2`, `temp3=Eth`, `temp4=Inlet1`; `FAN4..6`. MegaRAC `PDK_OnTaskStartup` initializes reg `0x22` (`0x2a`) on this chip. |
| `0x44` | Shared trunk | SMBus / PCH-BMC notify slave | `reg 0x03=0x04`, other regs `0x00` |
| `0x48` | Shared trunk | Unconfigured / passive 1-byte slave | Returns `0xff` across all registers |
| `0x70` | Shared trunk | `PCA9548A` 8-channel I2C mux | No VRM controllers (`0x60..0x7x` or PMBus) found on any channel `ch0..ch7` |

## 3. BMC I2C (`i2c-0..8`), ADC, PECI & Firmware Audit

Cross-referenced live MegaRAC SP probes (`i2c-test`, `adcapp`, `peciapp`) against decompiled OpenBMC DTB (`20_kernel.bin` FDT #6 `@0x30b498`), OpenBMC `entity-manager` (`dpc627-a-system.json`, PSU JSONs), and MegaRAC SP `IMB760.PRJ` / `IPMI.conf` / `libipmipdk.so.2.5.10` (IDA Pro):

| BMC Interface | OpenBMC DTB / MegaRAC Config | Live Probe Result | Conclusion |
| --- | --- | --- | --- |
| `i2c-0` | Shared SMBus (`PRIMARY_IPMB_I2C_BUS_NUM=0`) | 8-bit: `0x00, 0x10, 0x44(0x22), 0x50(0x28), 0x5e(0x2f), 0x88(0x44), 0x90(0x48), 0xe0(0x70)` | Exact match to Host `i2c-0` |
| `i2c-1, 2, 4, 5, 6` | `i2c-1=THIRD_IPMB / NM`, `i2c-4=SECONDARY_IPMB` | 0 responding devices on scan | No sensors / VRMs; IPMI bridge to ME (`-b 6 -t 0x2c`) times out (`0xc3`) |
| `i2c-3` | `EEPROM_I2C_BUS_NUM=3` | 8-bit `0xa0` (`0x50`), `0xa2` (`0x51`) | Board FRU EEPROMs |
| `i2c-7` | Enabled in OpenBMC DTB (`i2c-bus@300`) | `--scan` reports 23 even-addr ghost ACKs in ~86 s; **every read (`-r`, `-m 1 -d 0x8d`) fails `errno 121` (`EREMOTEIO` / NACK)** | Redundant CRPS PSU PMBus (`0x58/0x59` in OpenBMC PSU configs); empty with standard ATX PSU |
| `i2c-8` | Disabled in OpenBMC DTB | Scan hangs/empty | Unused |
| `adcapp` (`ch0..15`) | 16 AST2500 ADC channels | `ch0..4` stable (`+12V/+5V/+3.3V/+5VSB/+3VSB`); `ch15=0 mV`; `ch5..14` drift monotonically downward regardless of CPU heat/cool cycle | `ch5..14` are high-Z floating pins, **not** NTC thermistors |
| `peciapp` | MegaRAC `PECI_over_IPMI=YES`; OpenBMC DTB `peci@1e78b000` `okay` | `peciapp -t 48/49 -p / -g / -R PCS` all fail | PECI inactive under MegaRAC SP (needs separate check if PECI trace is routed or requires OpenBMC/jumper) |

## 4. IDA Pro PCU B2P SVID Findings (`UncoreInitPeim` & `PpmInitializeDxe`)

Decompiling `UncoreInitPeim` (`sub_FFC77AB0`, `sub_FFCE8BF4`) and `PpmInitializeDxe` (`sub_27B4`, `sub_463C`) exposed the exact Ice Lake-SP PCU B2P Mailbox SVID protocol on `7f:1e.1` / `ff:1e.1` (`DATA = 0x8c`, `INTERFACE = 0x90`):

- **`B2P cmd 0x87`**: reads DRAM VR presence bitmap (`4` bits for MC0..MC3).
- **`B2P cmd 0x04` (`MAILBOX_BIOS_CMD_VR_INTERFACE`)**:
  - `INTERFACE (0x90) = 0x80000000 | (vr_addr << 8) | 0x04` (DRAM VRs use `vr_addr = 0x10, 0x12, 0x14, 0x16`).
  - `DATA (0x8c) = (svid_reg << 16) | 0x07` (`0x07 = SVID GetReg`, e.g., `0x00050007` reads Protocol ID reg `0x05`; reg `0x17` is `VR_TEMP`, `0x15` is `IOUT`).
- **`B2P cmd 0x80`**: sets DRAM VDDQ voltage over SVID (`900..1850 mV`, 5 mV or 10 mV VID step based on reg `0x05` — directly relevant for future `1.35 V` VDIMM BIOS patching in [`roadmap.md`](roadmap.md)).
- **Runtime limitation**: once BIOS completes POST (`7f:1e.1 +0x94 = 0x00001e1e`, `BIOS_RESET_CPL` bits 1..4 set), writes to `0x8c`/`0x90` from Linux are silently ignored (`0x8c` remains frozen at `0x06000702`). Thus SVID `GetReg` cannot be polled from Linux userspace without a pre-CPL4 BIOS hook or working BMC PECI.

## 5. Empirical 25-Second Load-Delta Sensor Mapping

Controlled **25-second** 72-thread AVX2 FMA burn at stock `0 mV` (`~500 W` combined CPU power, `MSR 0x64F` sticky log cleared before start), sampled at `t=0s` (idle), `t=21s` (peak), and `t=33s` (`+8 s` thermal soak):

| Sensor / Register | Idle (`t=0s`) | Peak (`t=21s` 72T AVX2) | Post+8s (`t=33s`) | Delta & Physical Meaning |
| --- | --- | --- | --- | --- |
| `coretemp` Pkg 0 / Pkg 1 | `31.0 / 31.0 °C` | `52.0 / 50.0 °C` | `38.0 / 39.0 °C` | `+21 / +19 °C` (CPU dies) |
| **`nct7802@28 temp3` (`MB Temp`)** | **`33.1 °C`** | **`38.6 °C`** | **`36.5 °C`** | **`+5.5 °C` peak / `+3.4 °C` soak — ONLY thermistor tracking CPU/VRM heat** |
| `nct7802@28 temp1 / 2 / 4` | `31.1 / 33.0 / 31.0 °C` | `31.1 / 33.1 / 31.0 °C` | `31.1 / 33.1 / 31.0 °C` | `≤ +0.1 °C` (`Outlet2 / PCH / Outlet1`) |
| `nct7802@2f temp1 / 2 / 3 / 4` | `30.2 / 38.6 / 36.1 / 30.0 °C` | `30.4 / 38.8 / 36.2 / 30.4 °C` | `30.4 / 38.8 / 36.2 / 30.4 °C` | `≤ +0.4 °C` (`Inlet2 / M.2 / Eth / Inlet1`) |
| `ipmitool sdr` (`SYS1 / CPU1 / SYS2/CPU2`) | `30 / 38 / 36 °C` | **`30 / 38 / 36 °C`** | **`30 / 38 / 36 °C`** | **`0 °C` change — proves MegaRAC SDR reads `nct7802@2f temp1..3`, NOT CPU/VRM!** |
| `f81768d-isa-0a20` `temp1 / temp2` | `30.0 / 30.0 °C` | `31.0 / 31.0 °C` | `31.0 / 31.0 °C` | `+1.0 °C` (Super I/O local / ambient); `in0..10` unchanged |
| `pch_lewisburg` `temp1` | `42.0 °C` | `40.0 °C` | `40.0 °C` | PCH die only |
| **`MSR 0x64F` (`CORE_PERF_LIMIT_REASONS`)** | `0x00000000` (cleared) | **`0x81808100`** (both) | **`0x81800000`** (both) | **`VR_TDC` (bit 23) triggered; `VR_THERM_ALERT` (bit 6/22) = `0`; `PROCHOT#` (bit 0/16) = `0`** |

## 6. Safe Operating Protocol Until External VRM Probe Is Added

1. **Always poll `MSR 0x64F` before and after any heavy test**: clear sticky bits (`wrmsr 0x64f 0` on `cpu0` and `cpu36`), then verify bits `6/22` (`VR_THERM_ALERT`) and `0/16` (`PROCHOT#`) stay `0`.
2. **Watch `nct7802@28 temp3`** as a qualitative thermal-soak proxy (not absolute MOSFET temperature — the PCB sensor lags real VRM silicon by tens of degrees).
3. **Prefer `-85 mV` FIVR undervolt (`bios-and-fivr-tuning.md`) during sustained tests**: dropping CPU draw by `40–70 W` cuts VRM current and $I^2R$ MOSFET dissipation substantially.
4. **Physical next steps**:
   - Inspect CPU0/CPU1 VRM controller IC markings on the board (identify exact PWM controller & whether a PMBus debug header exists).
   - Measure actual VRM MOSFET/inductor/heatsink peak temperature with an IR thermometer or K-type thermocouple during a controlled 60 s burst at `-85 mV` vs `0 mV`.
   - Optionally verify whether `aspeed,ast2500-peci` under OpenBMC can reach CPU0/CPU1 PECI (`0x30/0x31`) and read PCU/VR telemetry.
