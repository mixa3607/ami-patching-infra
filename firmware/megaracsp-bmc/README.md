# IMB760 MegaRAC SP BMC

Modded Axiomtek IMB760 MegaRAC SP 2.02.76714 BMC build (32 MiB AST2500 SPI image)
driven by [`profile.yaml`](profile.yaml) and [`tools/deno/megaracsp-build`](../../tools/deno/README.md).

Features:

- configurable BMC MAC address (`eth-mac.txt`, gitignored; falls back to `eth-mac.example.txt`);
- two-digit release suffix (`version.txt`);
- SSH shell access (`bak2shell` + `/conf/login-shell`);
- 8 MiB CramFS payload slot (`80_payload-slot-a.bin` at `0x016d0000`) carrying:
  - [`native-kvm/`](native-kvm/README.md) (hardware JPEG `videocap.ko`, static RFB 3.8 / noVNC server on `:8080`, `adviserd` HID adoption, native iUSB Virtual Media over HTTP Range / file upload, `ami-power-helper` noVNC host power controls, POST-code snoop, Basic Auth `admin:admin`);
  - [`payload/dio/`](payload/dio/README.md);
  - custom static BusyBox + Bash login tools (`payload/tools/`).
- target-side boot bootstrap and manifest verifier live under `payload/bootstrap/`.

## Build

Ensure `original/files/megaracsp-bmc.bin` and `vendor/uefi-mod-tools/install/uefi-mod-tools` exist, then optionally configure your MAC address and build:

```bash
printf '%s\n' 'DE:AD:BE:EF:EE:EF' > firmware/megaracsp-bmc/eth-mac.txt
./firmware/megaracsp-bmc/build.sh
```

Override the output directory name with `REPO_GIT_REF=local-test ./firmware/megaracsp-bmc/build.sh`.
Outputs are written to `firmware/megaracsp-bmc/build/<version>/`:

- `IMB760_BMC_mixa3607_mod-<ver>-<version>.bin`
- `manifest.json` (SHA-256 of the final image and every SPI partition)
