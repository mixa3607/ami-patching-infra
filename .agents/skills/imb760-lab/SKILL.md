---
name: imb760-lab
description: >-
  Runbook for operating, monitoring, flashing, and recovering the live Axiomtek
  IMB760 / Depo DPC627-A lab stand. Use this skill whenever working with the
  physical test board: querying or cycling AC power via the Home Assistant smart
  plug, running IPMI/SSH/noVNC checks, inspecting live POST codes or VGA frames,
  waiting for BMC or BIOS/MRC boot, flashing BMC firmware via socflash, or
  triaging hangs and failed boots.
---

# IMB760 Hardware Lab Stand Runbook

## 1. Load local configuration first

Never hardcode or commit lab IPs, FQDNs, MACs, passwords, or API tokens.
Read the gitignored local config for the active BMC family first:

- `docs/lab-hosts.local-megaracsp.yaml` (active MegaRAC SP setup)
- `docs/lab-hosts.local-openbmc.yaml` (future OpenBMC setup)

Schema reference: [`docs/lab-hosts.example.yaml`](../../../docs/lab-hosts.example.yaml).

Before touching the board, check `host.access`:

- `full`: disposable lab host — OS experiments, reboots, IPMI resets, and AC power cycles are permitted, but **never** risk permanent bricking (never cut AC during SPI flash; never flash BIOS via BMC; always keep a verified backup before flashing BMC).
- `read-only`: diagnostics only; ask the user before rebooting or modifying state.

## 2. Control channels

Substitute values from the active `docs/lab-hosts.local-*.yaml`:

### Smart plug (AC power + live wattage)

Run from `tools/deno/`:

```bash
deno task lab:power status            # state (on/off) + live watts
deno task lab:power status --json     # machine-readable JSON
deno task lab:power on                # apply AC power
deno task lab:power off               # cut AC power
deno task lab:power cycle --off-seconds 15   # full cold AC reset (drain PSU caps)
```

Use `--profile <name>` or `--config <path>` if multiple `docs/lab-hosts.local-*.yaml` files exist.

### IPMI (`lanplus`)

```bash
ipmitool -I lanplus -H <bmc.fqdn> -U <bmc.ipmi.user> -P <bmc.ipmi.pass> chassis power status
ipmitool -I lanplus -H <bmc.fqdn> -U <bmc.ipmi.user> -P <bmc.ipmi.pass> chassis power on|off|reset|cycle
ipmitool -I lanplus -H <bmc.fqdn> -U <bmc.ipmi.user> -P <bmc.ipmi.pass> mc info
ipmitool -I lanplus -H <bmc.fqdn> -U <bmc.ipmi.user> -P <bmc.ipmi.pass> lan print <bmc.ipmi.lan_channel>
ipmitool -I lanplus -H <bmc.fqdn> -U <bmc.ipmi.user> -P <bmc.ipmi.pass> mc reset cold
```

### Native KVM HTTP API (MegaRAC SP custom payload on `:8080`)

All endpoints require Basic Auth (`-u <bmc.novnc.user>:<bmc.novnc.pass>`):

```bash
curl -sS -u <user>:<pass> http://<bmc.fqdn>:8080/kvm/status     # {"video":"active","input":"enabled"}
curl -sS -u <user>:<pass> http://<bmc.fqdn>:8080/post-codes     # current + previous BIOS POST codes
curl -sS -u <user>:<pass> http://<bmc.fqdn>:8080/host/status    # host power state
curl -sS -u <user>:<pass> http://<bmc.fqdn>:8080/frame.jpg -o /tmp/frame.jpg  # live VGA screenshot
```

Inspect saved `/frame.jpg` directly with `read_file` to read BIOS Setup, UEFI Shell, GRUB, or kernel panics.

### SSH access

- **Host OS**: `ssh <host.ssh.user>@<host.fqdn>` (uses default SSH key; `sudo -n` is passwordless when `sudo: nopasswd`).
- **MegaRAC SP BMC**: `sshpass -p <bmc.ssh.pass> ssh <bmc.ssh.options...> <bmc.ssh.user>@<bmc.fqdn>` (MegaRAC SP OpenSSH 6.0 requires `-oHostKeyAlgorithms=+ssh-dss`).

## 3. Measured boot timings and power signatures

Measured on the dual-socket Ice Lake-SP ES (`606A5`, 32 GiB RAM) IMB760 stand from cold AC (`deno task lab:power on`):

| Milestone | Typical time | Wait budget before triage | Expected AC power |
| --- | ---: | ---: | ---: |
| AC applied → PSU inrush → early BMC init | `0–20 s` | — | `~85 W` spike → `~6 W` standby |
| Host auto-power-on + POST / MRC | `~45 s` | — | `~280–330 W` |
| BMC ICMP ping & IPMI `lanplus` up | `~60 s` | `120 s` | `~280–310 W` |
| Host POST complete → Ubuntu ping & SSH up | `~85 s` | `150 s` (normal) / **`360 s`** (cold MRC) | drops to `~160–185 W` |
| BMC SSH (`bak2shell` + `/var/payload`) up | `~90 s` | `150 s` | `~160–185 W` |
| BMC native KVM `:8080` (`ami-kvm-server`) up | `~130 s` | `180 s` | `~160–185 W` |
| BMC stock Web UI `:80` up | `~135 s` | `180 s` | `~160–185 W` |

Important timing caveats:

- **Do not panic at `T+15..35 s`**: `~6 W` with BMC unreachable is normal while AST2500 boots U-Boot and Linux 3.14.
- **Host boots before BMC web/noVNC**: host SSH often comes up around `T+85 s`, while `:8080` and `:80` finish initializing around `T+130–140 s`.
- **First boot after BIOS flash or NVRAM erase (cold MRC training)**: dual-socket Ice Lake-SP memory training can hold `~250–330 W` for **3–6 minutes** and trigger **1–2 automatic reboots**. Watch `/post-codes` (`0xb0..0xd3` advancing) instead of interrupting early.
- **BMC-only reboot (`mc reset cold` or after `socflash_x64`)**: host stays up if running; allow `120 s` for IPMI/SSH and `180 s` for `:8080`/`:80`.

### Power draw quick reference (`sensor.smartplug1_power`)

| Reading | Meaning |
| --- | --- |
| `0 W` | Smart plug OFF (no AC) |
| `~5–15 W` | AC present, host OFF (S5 standby) or early BMC boot (`T+5..35 s`) |
| `~250–330 W` | Host in POST / MRC memory training or heavy CPU load |
| `~160–185 W` | Host idle in Linux OS |

### Key AMI Aptio POST codes (`/post-codes`)

| Range / code | Phase |
| --- | --- |
| `0x01–0x3f`, `0xa1–0xaf`, `0xe0–0xee` | Early PEI / CPU / UPI init |
| `0xb0–0xd3` | Ice Lake-SP MRC memory training (slow on cold boot) |
| `0x60–0x9f` | DXE, PCI enumeration, console, BDS |
| `0xad`, `0xaf` | Ready To Boot / Exit Boot Services |
| `0xaa` | ACPI mode entered (OS running) |

## 4. Triage and recovery ladder

Always inspect state **before** power-cycling: check `lab:power status`, `ipmitool chassis power status`, `/post-codes`, and `/frame.jpg`.

1. **Host OS unresponsive, BMC reachable**:
   - Check `/post-codes` and `/frame.jpg` to capture the failure (kernel panic, UEFI Shell, hang).
   - Run `ipmitool ... chassis power reset` (or `cycle` if `reset` does not recover), then wait up to `150 s`.
2. **Host stuck in POST / BIOS (`> 6 min` on cold MRC or `> 3 min` on normal boot)**:
   - Confirm `/post-codes` stopped changing over 30 s and inspect `/frame.jpg`.
   - Try `ipmitool ... chassis power cycle`.
   - If stuck in the same state after 2 IPMI cycles, perform a full cold AC reset: `deno task lab:power cycle --off-seconds 15` and wait up to `360 s`.
3. **BMC `:8080` or `:80` down while BMC SSH or IPMI works**:
   - Wait until `T+180 s` first (startup is slow).
   - Inspect BMC over SSH (`ps`, `mount | grep payload`, `dmesg | tail`, `/var/payload/native-kvm`).
   - If hung, run `ipmitool ... mc reset cold` and wait `180 s`.
4. **BMC completely unreachable (`> 120 s` after AC on, or after BMC flash)**:
   - **If host OS is still reachable over SSH**: ASPEED iRMP SoC Flash (`socflash_x64` in `host.flash.bmc_flash_dir`) flashes the BMC SPI chip directly from the host even when stock BMC firmware fails to boot. Restore a known-good backup image from `host.flash.bmc_flash_dir`.
   - **If both host and BMC are unreachable**: run one AC cold reset (`deno task lab:power cycle --off-seconds 15`) and wait `180 s`.
   - **If still dead after one AC cold reset**: stop immediately and ask the user for hardware 3.3 V SPI clip recovery. Do not loop AC power cycles.

## 5. Flashing checklists

### BMC flash (from host OS via `socflash_x64`)

1. Ensure the host is up over SSH and the smart plug will not be touched during flashing.
2. Copy the new 32 MiB `.bin` image into `host.flash.bmc_flash_dir` and verify its SHA-256 matches `manifest.json`.
3. Confirm a known-good backup `.bin` exists in `host.flash.bmc_flash_dir` (or dump the current SPI flash first).
4. Flash with `socflash_x64` under `sudo` from `host.flash.bmc_flash_dir`, wait for exit status `0`.
5. Wait `180 s` for BMC reboot, then verify:
   - `ipmitool ... mc info` and `lan print <lan_channel>` (expected MAC and DHCP IP);
   - BMC SSH login and `/var/payload` CramFS mount (`mount | grep payload`);
   - `:8080/kvm/status` (`video: active`, `input: enabled`) and `:8080/post-codes`;
   - `:80/index.html` returns HTTP `200`.

### BIOS flash (manual)

- BIOS flashing is currently manual via `AfuEfix64.efi` in UEFI Shell (never attempt to flash BIOS through BMC — SPI lines are not routed on IMB760).
- After flashing BIOS or erasing NVRAM, allow `3–6 min` for cold MRC memory training before assuming a hang.
