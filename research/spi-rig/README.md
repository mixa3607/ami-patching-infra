# External Hardware SPI Flasher & COM1 UART Rig (Orange Pi Zero 3)

Verified zero-desolder hardware-in-the-loop rig for autonomous BIOS SPI flashing (`W25Q256JVFQ`, 32 MiB, 3.3 V, SOIC-16) and continuous `COM1` serial logging on the Axiomtek IMB760 / Depo DPC627-A.

## Verified Hardware Stack (BOM)

- **Controller SBC:** Orange Pi Zero 3 (Allwinner H618, 1 GiB RAM, Armbian Noble 24.04 / Linux `6.18.x`, Ethernet LAN).
- **SPI Programmer:** `CJMCU-2232HL` (FTDI `FT2232HL` USB 2.0 High-Speed, Port A MPSSE only, plugged directly into the OPi Zero 3 USB-A port).
- **Bus Isolation:** 8-channel 5 V Active-LOW optocoupled relay board (`SRD-05VDC-SL-C`, `PC817` optocouplers, `JD-VCC` jumper **removed**), using `COM` + `NO` (Normally Open) terminals.
- **In-Circuit Flash Power:** Dedicated 3.3 V buck converter (e.g. `mini560` / `mini360` verified at `3.30–3.33 V` before connecting) wired to `K5 NO`.
- **Host Clip:** SOIC-16 clip clipped directly onto the soldered BIOS `W25Q256JVFQ` (keep clip-to-relay `COM` leads short, ~5–10 cm).
- **COM1 Serial Capture:** `MAX3232` RS-232 ↔ DB9 Female module wired to Orange Pi Zero 3 **native `UART5`** (`PH2`/`PH3` → `/dev/ttyS1`), plugged directly into the IMB760 rear I/O shield `COM1` DB9 Male port (no null-modem needed: IMB760 TX = Pin 3 `-9 V`, MAX3232 TX = Pin 2 `-6 V`).

```text
               LAN (SSH from lab:spi CLI)
                           │
               ┌───────────▼───────────┐
               │   Orange Pi Zero 3    │
               │ (Armbian + imb760-spi)│
               └──┬────────┬────────┬──┘
                  │        │        │
      USB 2.0 HS  │   GPIO │        │ Native UART5 (/dev/ttyS1)
      (480 Mbps)  │  (3.3V)│        │ Pin 8 PH2 TX / Pin 10 PH3 RX
                  ▼        │        ▼
         ┌──────────────┐  │  ┌────────────┐
         │ CJMCU-2232HL │  │  │  MAX3232   │
         │   (Port A)   │  │  │ RS232<>DB9 │
         └──────┬───────┘  │  └─────┬──────┘
                │          ▼        │ DB9 (115200 8N1)
  3.3V Buck ────┼──►┌────────────┐  ▼
   (K5 NO)      └──►│ 8-ch Relay │ IMB760 Rear COM1
                    │  (NO air-  │ (0x3F8 / ttyS0)
                    │    gap)    │
                    └─────┬──────┘
                          │ Short clip leads (~5-10 cm)
                          ▼
               SOIC-16 Clip on soldered
                W25Q256JVFQ (32 MiB)
```

## Wiring Reference

### 1. Relay Board Power (CRITICAL for 3.3 V H618 GPIOs)

- **Remove the yellow `JD-VCC ↔ VCC` jumper!**
- **`JD-VCC` + `GND` (3-pin header):** 5 V coil supply (OPi `Pin 2/4` 5 V + `Pin 6` GND with a solid 5 V 2 A+ PSU, or external 5 V supply).
- **`VCC` (10-pin control header):** OPi **`Pin 1` (`3.3V`)**. Never feed 5 V into the 10-pin `VCC` pin when connected to 3.3 V H618 GPIOs.

### 2. Orange Pi Zero 3 (26-pin) → Relay Control & `MAX3232`

All lines below are on `gpiochip1` (`300b000.pinctrl`) and verified `UNCLAIMED` with no pull-down quirks:

| Function | Relay / Module Pin | OPi Pin | SoC Pin | `gpiochip1` Line |
| --- | --- | :---: | :---: | :---: |
| Optocoupler logic power | `VCC` (10-pin) | **Pin 1** | `3.3V` | — |
| Relay coil power | `JD-VCC` (3-pin, jumper off) | **Pin 2 / 4** | `5V` | — |
| Ground | `GND` (3-pin) | **Pin 6** | `GND` | — |
| SPI `CLK` | `IN1` | **Pin 5** | `PH4` | `228` |
| SPI `MOSI` | `IN2` | **Pin 11** | `PC6` | `70` |
| SPI `MISO` | `IN3` | **Pin 12** | `PC11` | `75` |
| SPI `CS#` | `IN4` | **Pin 15** | `PC8` | `72` |
| Flash `VCC` (3.3 V buck) | `IN5` | **Pin 19** | `PH7` | `231` |
| Flash `GND` | `IN6` | **Pin 21** | `PH8` | `232` |
| Spare / `HOLD#` | `IN7` | **Pin 24** | `PH9` | `233` |
| Spare / `JCMOS` | `IN8` | **Pin 26** | `PC10` | `74` |
| COM1 UART TX (`UART5`) | `MAX3232` TTL TX/RX | **Pin 8** | `PH2` | *(uart5)* |
| COM1 UART RX (`UART5`) | `MAX3232` TTL RX/TX | **Pin 10** | `PH3` | *(uart5)* |
| `MAX3232` power | `MAX3232` `VCC` | **Pin 17** | `3.3V` | — |
| `MAX3232` ground | `MAX3232` `GND` | **Pin 14** | `GND` | — |

### 3. Relay Terminals (`NO` ↔ `COM`) → `CJMCU-2232HL` & `W25Q256JVFQ` (SOIC-16)

Use **only `COM` and `NO`** terminals so the SPI bus is physically disconnected whenever relays are off or the OPi is unpowered. `WP#` (Pin 9) and `HOLD#` (Pin 1) are pulled up by the IMB760 board once `VCC` is energized and do not need relay channels.

| Relay | Signal | `NO` Side | `COM` Side (`W25Q256JVFQ` SOIC-16) |
| :---: | :---: | --- | --- |
| **K1** | `CLK` | `CJMCU-2232HL` `AD0` | **Pin 16** (`CLK`) |
| **K2** | `MOSI` | `CJMCU-2232HL` `AD1` | **Pin 15** (`DI / IO0`) |
| **K3** | `MISO` | `CJMCU-2232HL` `AD2` | **Pin 8** (`DO / IO1`) |
| **K4** | `CS#` | `CJMCU-2232HL` `AD3` | **Pin 7** (`CS#`) |
| **K5** | `VCC` | **Dedicated 3.3 V buck `+`** | **Pin 2** (`VCC`) |
| **K6** | `GND` | Common `GND` (`CJMCU-2232HL` + 3.3 V buck `-`) | **Pin 10** (`GND`) |

## Verified Hardware Gotchas (Lessons Learned Live)

1. **Avoid `PC9` (Pin 7, line 73):** tied to a kernel IRQ on Armbian H618 (`gpioset` fails with `Input/output error`).
2. **Avoid `PC5` (Pin 13, line 69):** has an on-PCB pull-down on Orange Pi Zero 3, causing Active-LOW optocoupler LEDs to glow dimly when idle.
3. **Avoid `74HC244` buffers:** `HC` lacks `Ioff` partial-power-down protection; unpowered clamp diodes short the motherboard SPI bus during boot. Mechanical `NO` relays give a true air-gap.
4. **Do not power in-circuit `W25Q256JVFQ` from `CJMCU-2232HL`'s onboard 3.3 V LDO:** under the IMB760 `3.3V_SB` standby rail load it sags to `2.57 V` (below Winbond's `2.7 V` minimum). A dedicated 3.3 V buck (`3.329 V` measured) eliminates brownouts and keeps the OPi PMIC (`AXP313A`) isolated.
5. **Do not use `FT2232HL` Port B (`ftdi_sio`) for COM1 on Armbian 6.18 `ehci-platform`:** opening `/dev/ttyUSB1` triggers `-110` (`ETIMEDOUT`) USB lockups that wedge the entire `FT2232H` chip and break `flashrom` too. Moving `MAX3232` to native `UART5` (`/dev/ttyS1`) leaves `FT2232H` 100% dedicated to `flashrom` at 480 Mbps.
6. **SPI Clock Speed:** `divisor=2` (30 MHz) exceeds the round-trip timing budget through relays + clip; `divisor=4` (15 MHz) works cleanly, and `divisor=6` (10 MHz) is the recommended default with wide timing margin.
7. **Relay Power Sequencing:** `imb760-spi` connects `IN6 (GND) → IN5 (VCC) → IN4 (CS#) → IN1..3 (CLK/MOSI/MISO)` staggered by `60 ms` to avoid 5 V inrush dips and signal-pin back-powering, and disconnects in reverse order via `trap` on any exit.

## Measured Live Performance (`W25Q256JV_Q`, 32 MiB)

| Operation | Clock | Measured Time | Verification |
| --- | :---: | :---: | --- |
| Full 32 MiB read | 10 MHz (`divisor=6`) | **29.7 s** | Bit-perfect SHA-256 across 2 consecutive reads |
| Full 32 MiB read | 15 MHz (`divisor=4`) | **21.0 s** | Bit-perfect SHA-256 |
| Incremental `--bios-only` write (`--ifd -i bios`, 64 KiB changed) | 10 MHz (`divisor=6`) | **1m 02s** | `flashrom` `VERIFIED` + independent readback |
| Full 32 MiB write + verify (from blank `0xFF`) | 10 MHz (`divisor=6`) | **3m 43s** | `flashrom` `VERIFIED` + independent readback |
| Full 32 MiB chip erase (`-E`, 4 KiB sectors) | 15 MHz (`divisor=4`) | **6m 30s** | Clean `0xFF` |
| Cold IMB760 boot into Ubuntu Linux with clip permanently attached | — | **~57 s** | Host SSH + BMC `/post-codes` + live COM1 BIOS text |

## Bootstrapping a Fresh Orange Pi Zero 3

Flash **Armbian Noble (Ubuntu 24.04) CLI** onto microSD, boot the Orange Pi Zero 3 with SSH key access, and run the idempotent bootstrap script from this directory:

```bash
scp research/spi-rig/bootstrap-orangepi.sh armbian@<opi-ip>:/tmp/
ssh armbian@<opi-ip> 'chmod +x /tmp/bootstrap-orangepi.sh && sudo /tmp/bootstrap-orangepi.sh armbian'
```

Reboot the Orange Pi Zero 3 when prompted so the `overlays=uart5` device-tree overlay activates `/dev/ttyS1` (`-> /dev/ttyIMB760_COM1`).

### Post-Bootstrap Verification

1. **Relay click test** (before clipping onto live board, or with AC unplugged):
   ```bash
   ssh armbian@<opi-ip> 'imb760-spi test-click'
   ```
2. **UART5 loopback test** (short DB9 Pin 2 + Pin 3 on unplugged `MAX3232`):
   ```bash
   ssh armbian@<opi-ip> 'printf "UART5_LOOPBACK_OK\r\n" > /dev/ttyIMB760_COM1 && sleep 0.2 && tail -n 5 /var/log/imb760-com1.log'
   ```
3. **Configure lab host entry** in `docs/lab-hosts.local-<profile>.yaml` (see [`docs/lab-hosts.example.yaml`](../../docs/lab-hosts.example.yaml)):
   ```yaml
   recovery:
     spi_flasher:
       configured: true
       provider: ssh-imb760-spi
       ip: 192.0.2.30
       ssh:
         port: 22
         auth: key
         user: armbian
         options: []
       command: imb760-spi
       chip: W25Q256JV_Q
       divisor: 6
       power_off_wait_sec: 15
       uart_device: /dev/ttyIMB760_COM1
       uart_baud: 115200
       uart_log: /var/log/imb760-com1.log
       tool: deno task lab:spi
   ```
4. **End-to-end lab CLI usage** (from `tools/deno/`):
   ```bash
   deno task lab:spi --profile megaracsp status
   deno task lab:spi --profile megaracsp probe --power-on
   deno task lab:spi --profile megaracsp read /tmp/imb760-backup.bin --power-on
   deno task lab:spi --profile megaracsp write /path/to/new.rom --bios-only --power-on
   deno task lab:spi --profile megaracsp uart-clear
   deno task lab:spi --profile megaracsp uart-tail --lines 120
   ```
