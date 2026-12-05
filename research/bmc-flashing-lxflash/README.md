# Flashing IMB760 BMC from Host OS via ASPEED `socflash_x64`

Verified end-to-end procedure, real timings, and gotchas observed while flashing a freshly built 32 MiB `megaracsp-bmc` image onto the live Axiomtek IMB760 / Depo DPC627-A stand from Ubuntu Linux using ASPEED iRMP SoC Flash (`lxflash_v12000`, `socflash_x64` v1.20.00).

## Hardware & tool facts

- **Host PCI device**: ASPEED AST2500 (`1a03:2000` / `1a03:2500 rev 41`) on PCI `05:00.0` (P2A MMIO bridge).
- **Target SPI flash**: `CS0`, Winbond `W25Q256/257` (`Flash ID: 1940ef`, 32 MiB = `33554432` bytes).
- **Recovery property**: `socflash_x64` accesses the AST2500 FMC SPI controller over PCIe P2A directly from the host OS and works even if the BMC OS fails to boot.
- **Host stability**: the host Linux OS remains running and reachable over SSH throughout the entire flash and subsequent BMC watchdog reboot.

## Critical gotchas discovered live

1. **Always set the real BMC MAC before building**:
   - `firmware/megaracsp-bmc/build.sh` falls back to `eth-mac.example.txt` (`aa:bb:cc:dd:ee:ff`) if gitignored `firmware/megaracsp-bmc/eth-mac.txt` is absent.
   - Always write the board's real MAC (from gitignored `docs/lab-hosts.local-*.yaml`) to `firmware/megaracsp-bmc/eth-mac.txt` and check `"mac"` in `build/<ref>/manifest.json` before flashing, otherwise DHCP reservations and IPMI LAN addressing break.
2. **Non-interactive SSH hang + hidden prompt**:
   - `socflash_x64` unconditionally prompts on `stdin`:
     ```text
     Press y to continue if you are agree ....
     ```
   - Over non-interactive SSH without stdin, it blocks forever in `read(0, ...)`. Because `stdout` is block-buffered on a pipe (non-TTY), the prompt is not even printed until the process is killed.
   - **Fix**: always invoke with `printf 'y\n' | sudo -n stdbuf -o0 ./socflash_x64 ...`.
3. **BMC freezes during read/write and resets via WDT afterward**:
   - Even a read-only backup (`of=<backup.bin>`) halts the AST2500 ARM core during SPI access and triggers a BMC watchdog reset when done.
   - **Best practice**: combine backup and flash into **one** command (`of=<backup.bin> if=<new.bin> option=i`) so the BMC only resets once.
   - `option=i` enforces `image_size == flash_size` (32 MiB). Without `option=f`, `socflash_x64` compares 64 KiB sectors and skips unchanged ones (e.g. U-Boot, kernel, stock web CramFS), reducing flash time and wear while still verifying every written sector.
4. **`/post-codes` returns HTTP 503 right after a BMC-only reboot**:
   - Because the host stayed booted in Linux while the BMC rebooted, the AST2500 LPC snoop buffer (`/usr/local/bin/bioscode 0`) is empty until the next host POST. This is expected and does not indicate a failure.

## Verified end-to-end procedure

1. **Build with real BMC MAC** (from repo root):
   ```bash
   printf '%s\n' '<bmc.mac>' > firmware/megaracsp-bmc/eth-mac.txt
   REPO_GIT_REF=v2-live ./firmware/megaracsp-bmc/build.sh
   jq '{mac, final_sha256}' firmware/megaracsp-bmc/build/v2-live/manifest.json
   ```
2. **Upload and verify SHA-256 + exact 32 MiB size on host**:
   ```bash
   scp firmware/megaracsp-bmc/build/v2-live/IMB760_BMC_*.bin <host.user>@<host.fqdn>:<bmc_flash_dir>/
   ssh <host.user>@<host.fqdn> 'cd <bmc_flash_dir> && stat -c %s IMB760_BMC_*.bin && sha256sum IMB760_BMC_*.bin'
   ```
3. **Backup + flash in one non-interactive command**:
   ```bash
   ssh <host.user>@<host.fqdn> '
     cd <bmc_flash_dir>
     printf "y\n" | sudo -n stdbuf -o0 ./socflash_x64 \
       of=backup-before-v2.bin \
       if=IMB760_BMC_mixa3607_mod-03-v2-live.bin \
       option=i
   '
   ```
   Expected completion line: `Update Flash Chip O.K.` with exit code `0`.

## Measured timings (live IMB760 run)

| Phase | Measured duration | Notes |
| --- | ---: | --- |
| `socflash_x64` full 32 MiB backup + sector-diff flash + verify | `134 s` | Host OS remained up with zero interruption |
| Post-flash BMC ping & IPMI `lanplus` up | `~20–25 s` after `socflash_x64` exit | DHCP + MAC preserved (`lan print 1`) |
| Post-flash BMC SSH up | `~35–40 s` after exit | Custom `login-shell` → `/var/payload/tools/{bash,busybox}` |
| Post-flash native KVM `:8080` up | `~70–75 s` after exit | `run-ami-kvm-with-videocap.sh` + `adviserd` handoff |
| Post-flash stock Web UI `:80` up | `~80–85 s` after exit | HTTP `200` on `/index.html` |

## Post-flash verification checklist

1. `ipmitool -I lanplus -H <bmc.fqdn> -U <user> -P <pass> lan print <channel>` — verify expected MAC and DHCP IP.
2. BMC SSH:
   - `uptime` confirms fresh boot;
   - `mount | grep payload` confirms `/dev/loop0 on /var/payload type cramfs (ro,relatime)`;
   - `cd /var/payload && ./verify-manifest.sh` exits `0` with all files `OK`;
   - `command -v bash` / `command -v busybox` resolve to `/var/payload/tools/`;
   - `/var/payload/dio/dio` prints expected usage.
3. Native KVM `:8080`:
   - unauthenticated `GET /` → `401`;
   - authenticated `GET /kvm/status` → `{"video":"active","input":"enabled"}`;
   - authenticated `GET /frame.jpg` → `200`, valid `1024x768` JPEG.
4. Stock Web UI `:80/index.html` → `200`.
