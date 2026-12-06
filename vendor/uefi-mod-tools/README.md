# uefi-mod-tools

Pinned `mixa3607/uefi-mod-tools` (`master`, commit
`89c61bf8f7d6bbff3323ba64595b0efb9d36bc3f`).

Builds `install/uefi-mod-tools` (Linux x64 NativeAOT binary) inside Docker
(`mcr.microsoft.com/dotnet/sdk:10.0-noble-aot`).

## Fetch and build

```bash
./vendor/uefi-mod-tools/fetch.sh
```

## Subcommand contract used by this repository

Any future upgrade or cleanup of `uefi-mod-tools` must preserve these CLI
subcommands and their JSON/binary contracts:

- `smbios table2json`, `smbios extract-struct`, `smbios inject-struct`, `smbios json2table` — used by `tools/deno/ami-build` (`dmi` stage).
- `uefi nvar map`, `uefi nvar apply-patch` (multi-`--map`/`--patch`) — used by `tools/deno/ami-build` (`nvar-defaults` stage).
- `uefi setup-data map-ifr`, `uefi setup-data apply-patch` (multi-`--map`/`--patch`) — used by `tools/deno/ami-build` (`setup-data` stage).
- `uefi sct apply-patch` — used by `tools/deno/ami-build` (`sct` stage).
- `uefi fit map`, `uefi fit apply-patch` — used by `tools/deno/ami-build` (`mcodes` stage).
- `bin split`, `bin combine` — used by `extracted/{edk2-bios,megaracsp-bmc,openbmc}` and `tools/deno/megaracsp-build`.
- `uboot env-read`, `uboot env-write` — used by `tools/deno/megaracsp-build` (`uboot-env` stage).
