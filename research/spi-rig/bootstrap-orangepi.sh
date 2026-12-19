#!/usr/bin/env bash
# Idempotent bootstrap for an Axiomtek IMB760 SPI flasher + COM1 UART node on Orange Pi Zero 3 (Armbian Noble).
# Usage: sudo ./bootstrap-orangepi.sh [target-user]
set -euo pipefail

if [[ "${EUID}" -ne 0 ]]; then
  echo "ERROR: run this script as root (e.g. sudo $0 [user])" >&2
  exit 1
fi

TARGET_USER="${1:-${SUDO_USER:-armbian}}"
if ! id "${TARGET_USER}" >/dev/null 2>&1; then
  echo "ERROR: user '${TARGET_USER}' does not exist" >&2
  exit 1
fi

echo "[1/7] Installing packages (flashrom, gpiod, python3)..."
export DEBIAN_FRONTEND=noninteractive
apt-get update
apt-get install -y flashrom gpiod python3

echo "[2/7] Adding ${TARGET_USER} to plugdev and dialout groups..."
usermod -aG plugdev,dialout "${TARGET_USER}"

echo "[3/7] Enabling Allwinner H618 UART5 overlay (Pin 8 PH2 TX / Pin 10 PH3 RX -> /dev/ttyS1)..."
REBOOT_REQUIRED=0
ARMBIAN_ENV="/boot/armbianEnv.txt"
if [[ -f "${ARMBIAN_ENV}" ]]; then
  if grep -Eq '^overlays=.*\buart5\b' "${ARMBIAN_ENV}"; then
    echo "  uart5 overlay already enabled in ${ARMBIAN_ENV}"
  elif grep -Eq '^overlays=' "${ARMBIAN_ENV}"; then
    sed -i 's/^overlays=\(.*\)$/overlays=\1 uart5/' "${ARMBIAN_ENV}"
    REBOOT_REQUIRED=1
  else
    echo 'overlays=uart5' >> "${ARMBIAN_ENV}"
    REBOOT_REQUIRED=1
  fi
else
  echo "WARNING: ${ARMBIAN_ENV} not found; enable sun50i-h616-uart5 overlay manually." >&2
fi

echo "[4/7] Installing udev rules (/etc/udev/rules.d/99-imb760-rig.rules)..."
cat > /etc/udev/rules.d/99-imb760-rig.rules <<'RULES'
# FT2232HL programmer (Port A = SPI via flashrom/libftdi)
SUBSYSTEM=="usb", ATTR{idVendor}=="0403", ATTR{idProduct}=="6010", MODE="0660", GROUP="plugdev"

# Orange Pi Zero 3 native UART5 (5001400.serial -> ttyS1, Pin 8 PH2 TX / Pin 10 PH3 RX)
SUBSYSTEM=="tty", KERNEL=="ttyS1", SYMLINK+="ttyIMB760_COM1", GROUP="dialout", MODE="0660"

# Orange Pi Zero 3 main GPIO controller (gpiochip1 / 300b000.pinctrl)
SUBSYSTEM=="gpio", KERNEL=="gpiochip1", MODE="0660", GROUP="plugdev"
RULES

echo "[5/7] Installing /etc/imb760-spi.conf and /usr/local/bin/imb760-spi..."
cat > /etc/imb760-spi.conf <<'CONF'
# Axiomtek IMB760 SPI flash rig configuration (Orange Pi Zero 3 + 8-ch Active-LOW relay + CJMCU-2232HL)
# Avoids PC9 (Pin 7, kernel IRQ-locked) and PC5 (Pin 13, PCB pull-down causing dim LED glow).

GPIO_CHIP="gpiochip1"
FT2232_PORT="A"
CHIP_NAME="W25Q256JV_Q"
DEFAULT_DIVISOR="6"   # 60MHz / 6 = 10 MHz (reliable through clip + relays; use 4 for 15MHz or 10 for 6MHz)
STAGGER_SEC="0.06"    # Delay between relay clicks to avoid 5V inrush dip

# Active-LOW relay board: 0 = CLOSED (ON / flash mode), 1 = OPEN (OFF / host boot mode)
RELAY_ON_VAL="0"
RELAY_OFF_VAL="1"

declare -A RELAY_LINE=(
  [IN1]=228   # Pin 5  (PH4)  - CLK  (W25Q256 pin 16 <-> FT2232 AD0)
  [IN2]=70    # Pin 11 (PC6)  - MOSI (W25Q256 pin 15 <-> FT2232 AD1)
  [IN3]=75    # Pin 12 (PC11) - MISO (W25Q256 pin 8  <-> FT2232 AD2)
  [IN4]=72    # Pin 15 (PC8)  - CS#  (W25Q256 pin 7  <-> FT2232 AD3)
  [IN5]=231   # Pin 19 (PH7)  - VCC  (W25Q256 pin 2  <-> dedicated 3.3V buck)
  [IN6]=232   # Pin 21 (PH8)  - GND  (W25Q256 pin 10 <-> common GND)
  [IN7]=233   # Pin 24 (PH9)  - AUX1 / HOLD#
  [IN8]=74    # Pin 26 (PC10) - AUX2 / JCMOS
)

declare -A RELAY_DESC=(
  [IN1]="CLK  (Pin 5  / PH4)"
  [IN2]="MOSI (Pin 11 / PC6)"
  [IN3]="MISO (Pin 12 / PC11)"
  [IN4]="CS#  (Pin 15 / PC8)"
  [IN5]="VCC  (Pin 19 / PH7)"
  [IN6]="GND  (Pin 21 / PH8)"
  [IN7]="AUX1 (Pin 24 / PH9)"
  [IN8]="AUX2 (Pin 26 / PC10)"
)

# Order to close when entering FLASH mode: GND -> VCC -> signals (prevents back-powering through signal pins)
SPI_CONNECT_ORDER=(IN6 IN5 IN4 IN1 IN2 IN3)
# Order to open when leaving FLASH mode: signals -> VCC -> GND
SPI_DISCONNECT_ORDER=(IN1 IN2 IN3 IN4 IN5 IN6 IN7 IN8)
# Channels tested by `imb760-spi test-click`
TEST_CHANNELS=(IN1 IN2 IN3 IN4 IN5 IN6 IN7 IN8)
CONF

cat > /usr/local/bin/imb760-spi <<'SCRIPT'
#!/usr/bin/env bash
set -euo pipefail

CONF="/etc/imb760-spi.conf"
LOCK="/tmp/imb760-spi.lock"

# shellcheck source=/etc/imb760-spi.conf
source "$CONF"

set_line() {
  local line="$1"
  local val="$2"
  gpioset "$GPIO_CHIP" "${line}=${val}"
}

relays_off() {
  local ch line
  local lines=()
  for ch in "${SPI_DISCONNECT_ORDER[@]}"; do
    line="${RELAY_LINE[$ch]}"
    set_line "$line" "$RELAY_OFF_VAL" || true
    lines+=("$line")
    sleep 0.02
  done
  # Release lines back to high-Z input so nothing is driven when idle
  gpioget "$GPIO_CHIP" "${lines[@]}" >/dev/null 2>&1 || true
}

relays_on() {
  local ch line
  for ch in "${SPI_CONNECT_ORDER[@]}"; do
    line="${RELAY_LINE[$ch]}"
    set_line "$line" "$RELAY_ON_VAL"
    sleep "$STAGGER_SEC"
  done
  # Let flash VCC rail stabilize before flashrom probes
  sleep 0.15
}

cmd_status() {
  echo "=== FT2232HL USB ==="
  lsusb -d 0403:6010 || echo "NOT FOUND"
  echo "=== COM1 UART symlink ==="
  ls -la /dev/ttyIMB760_COM1 /dev/ttyS1 /dev/ttyUSB* 2>/dev/null || echo "No serial devices"
  echo "=== Relay pin map (${GPIO_CHIP}) ==="
  for ch in IN1 IN2 IN3 IN4 IN5 IN6 IN7 IN8; do
    printf "  %-4s line=%-3s %s\n" "$ch" "${RELAY_LINE[$ch]}" "${RELAY_DESC[$ch]}"
  done
  echo "=== Active SPI connect order ==="
  echo "  ${SPI_CONNECT_ORDER[*]}"
}

cmd_test_click() {
  trap 'relays_off' EXIT INT TERM
  relays_off
  for ch in "${TEST_CHANNELS[@]}"; do
    local line="${RELAY_LINE[$ch]}"
    echo "CLICK ON : $ch -> ${RELAY_DESC[$ch]} (line $line)"
    set_line "$line" "$RELAY_ON_VAL"
    sleep 0.45
    set_line "$line" "$RELAY_OFF_VAL"
    gpioget "$GPIO_CHIP" "$line" >/dev/null 2>&1 || true
    sleep 0.25
  done
  echo "Done. All relays OFF."
}

run_flashrom() {
  local divisor="$DEFAULT_DIVISOR"
  local args=()
  while [[ $# -gt 0 ]]; do
    case "$1" in
      --divisor)
        divisor="$2"
        shift 2
        ;;
      --bios-only)
        args+=(--ifd -i bios)
        shift
        ;;
      *)
        args+=("$1")
        shift
        ;;
    esac
  done

  trap 'relays_off' EXIT INT TERM
  echo "[imb760-spi] Closing SPI relays (${SPI_CONNECT_ORDER[*]})..."
  relays_on
  echo "[imb760-spi] Running flashrom (ft2232_spi:type=2232H,port=${FT2232_PORT},divisor=${divisor})..."
  local rc=0
  flashrom -p "ft2232_spi:type=2232H,port=${FT2232_PORT},divisor=${divisor}" -c "${CHIP_NAME}" "${args[@]}" || rc=$?
  echo "[imb760-spi] Opening all relays..."
  relays_off
  trap - EXIT INT TERM
  return "$rc"
}

usage() {
  cat <<USAGE
Usage: imb760-spi <command> [options]

Commands:
  status                              Show USB/UART/GPIO status and pin map
  relays-off                          Force all relays OPEN (safe for host boot)
  relays-on                           Close SPI relays (manual debug only!)
  test-click                          Click IN1..IN8 one by one to verify wiring
  probe [--divisor N]                 Probe SPI flash JEDEC ID safely
  read <file> [--bios-only] [--divisor N]   Read flash (full 32M or --bios-only)
  write <file> [--bios-only] [--divisor N]  Write+verify flash (full or --bios-only)
USAGE
}

exec 9>"$LOCK"
flock -n 9 || { echo "ERROR: another imb760-spi process holds $LOCK" >&2; exit 1; }

cmd="${1:-}"
shift || true

case "$cmd" in
  status)     cmd_status ;;
  relays-off) relays_off; echo "All relays OFF." ;;
  relays-on)  relays_on; echo "SPI relays ON. Remember to run 'imb760-spi relays-off' before powering host!" ;;
  test-click) cmd_test_click ;;
  probe)      run_flashrom "$@" ;;
  read)
    [[ $# -ge 1 ]] || { usage; exit 2; }
    out="$1"; shift
    run_flashrom -r "$out" "$@"
    ;;
  write)
    [[ $# -ge 1 ]] || { usage; exit 2; }
    in="$1"; shift
    run_flashrom -w "$in" "$@"
    ;;
  *)
    usage
    exit 2
    ;;
esac
SCRIPT
chmod 0755 /usr/local/bin/imb760-spi

echo "[6/7] Installing continuous COM1 UART logger service (/usr/local/bin/imb760-uart-logger)..."
cat > /usr/local/bin/imb760-uart-logger <<'PY'
#!/usr/bin/env python3
import os
import select
import termios
import time

DEV = os.environ.get("UART_DEV", "/dev/ttyIMB760_COM1")
BAUD = int(os.environ.get("UART_BAUD", "115200"))
LOG = os.environ.get("UART_LOG", "/var/log/imb760-com1.log")
MAX_BYTES = 10 * 1024 * 1024  # 10 MiB rotate

BAUD_MAP = {
    9600: termios.B9600,
    19200: termios.B19200,
    38400: termios.B38400,
    57600: termios.B57600,
    115200: termios.B115200,
}


def configure(fd: int, baud: int) -> None:
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0  # iflag
    attrs[1] = 0  # oflag
    attrs[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    attrs[3] = 0  # lflag (raw, no echo)
    b = BAUD_MAP.get(baud, termios.B115200)
    attrs[4] = b
    attrs[5] = b
    attrs[6][termios.VMIN] = 1
    attrs[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, attrs)


def main() -> None:
    while True:
        try:
            fd = os.open(DEV, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
            configure(fd, BAUD)
        except OSError:
            time.sleep(2)
            continue

        os.makedirs(os.path.dirname(LOG), exist_ok=True)
        with open(LOG, "ab", buffering=0) as logf:
            hdr = (
                f"\n--- [imb760-uart-logger] opened {DEV} @ {BAUD} "
                f"at {time.strftime('%Y-%m-%d %H:%M:%S')} ---\n"
            ).encode()
            logf.write(hdr)
            try:
                while True:
                    r, _, _ = select.select([fd], [], [], 1.0)
                    if not r:
                        continue
                    data = os.read(fd, 4096)
                    if not data:
                        break
                    logf.write(data)
                    if logf.tell() > MAX_BYTES:
                        logf.seek(0)
                        logf.truncate()
            except OSError:
                pass
            finally:
                try:
                    os.close(fd)
                except OSError:
                    pass
        time.sleep(1)


if __name__ == "__main__":
    main()
PY
chmod 0755 /usr/local/bin/imb760-uart-logger

cat > /etc/systemd/system/imb760-uart-logger.service <<UNIT
[Unit]
Description=IMB760 COM1 UART continuous logger (/dev/ttyIMB760_COM1)
After=dev-ttyIMB760_COM1.device local-fs.target

[Service]
Type=simple
User=${TARGET_USER}
Group=dialout
Environment=UART_DEV=/dev/ttyIMB760_COM1
Environment=UART_BAUD=115200
Environment=UART_LOG=/var/log/imb760-com1.log
ExecStart=/usr/local/bin/imb760-uart-logger
Restart=always
RestartSec=2

[Install]
WantedBy=multi-user.target
UNIT

touch /var/log/imb760-com1.log
chown "${TARGET_USER}:dialout" /var/log/imb760-com1.log
chmod 0664 /var/log/imb760-com1.log

echo "[7/7] Reloading udev and systemd..."
udevadm control --reload-rules
udevadm trigger --subsystem-match=gpio --subsystem-match=usb --subsystem-match=tty
systemctl daemon-reload
systemctl enable --now imb760-uart-logger.service

imb760-spi relays-off
imb760-spi status

if [[ "${REBOOT_REQUIRED}" -eq 1 ]]; then
  echo ""
  echo ">>> Reboot required to activate overlays=uart5 (/dev/ttyS1 -> /dev/ttyIMB760_COM1): run 'sudo reboot'"
fi
