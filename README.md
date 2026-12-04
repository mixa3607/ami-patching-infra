# IMB760 Firmware Workshop

Firmware research and build workshop for the **Axiomtek IMB760 / Depo DPC627-A**
dual-socket LGA4189 server motherboard.

This is not a single application: each tool, extraction, and firmware target has
its own local entry point grouped by owner and purpose.

> [!CAUTION]
> Flashing a broken BIOS or BMC image can brick the board. Always verify
> SHA-256 digests, keep a known-good SPI dump, and have hardware recovery
> ready (3.3 V SPI programmer clip for BIOS/BMC, or ASPEED SoC Flash for BMC).
> See [`docs/hardware-imb760.md`](docs/hardware-imb760.md).

## Data flow

```text
original/files + vendor/*/install           -> extracted/*/output
vendor/*/install + tools/*/install          -> firmware/*/build
original/files + firmware/* + tools/deno    -> ready-to-flash ROM / ISO / BMC bin
original/files / extracted/*/output         -> research/*
```

Generated outputs (`original/files/`, `vendor/*/install/`, `extracted/*/output/`,
`tools/*/install/`, `firmware/*/build/`) stay out of Git. Supported builds never
depend on `research/`.

## Quick start

All commands run from the repository root on Linux/WSL with Bash, `curl`, `jq`,
`unzip`, Docker Buildx, and Deno 2.9.6+.

```bash
# 1. Fetch and verify immutable baseline firmware dumps and AfuEfix64.efi.
./original/fetch.sh
./original/check.sh

# 2. Build pinned third-party tools and microcode catalog.
./vendor/uefitool-ne/fetch.sh
./vendor/uefitool-oe/fetch.sh
./vendor/ifrextractor/fetch.sh
./vendor/uefi-mod-tools/fetch.sh
./vendor/cpumicrocodes/fetch.sh

# 3. Build repository-owned UEFITool CLI wrappers.
./tools/uefitool-ne-cli/build.sh
./tools/uefitool-oe-cli/build.sh

# 4. Extract any baseline firmware on demand (refuses to overwrite existing output).
./extracted/ami-bios/extract.sh
./extracted/megaracsp-bmc/extract.sh
./extracted/edk2-bios/extract.sh
./extracted/openbmc/extract.sh

# 5. Build supported modded firmwares.
./firmware/ami-bios/build.sh
./firmware/megaracsp-bmc/build.sh
```

## Components

- [`original/`](original/README.md) — baseline firmware images and integrity check.
- [`vendor/`](vendor/) — pinned third-party tool recipes (`uefitool-ne`, `uefitool-oe`, `ifrextractor`, `uefi-mod-tools`, `cpumicrocodes`).
- [`extracted/`](extracted/README.md) — reproducible dump/IFR/filesystem extraction for AMI BIOS, EDK2 BIOS, MegaRAC SP BMC, and OpenBMC.
- [`tools/`](tools/) — `uefitool-ne-cli`, `uefitool-oe-cli`, and the [`tools/deno/`](tools/deno/README.md) workspace.
- [`firmware/ami-bios/`](firmware/ami-bios/README.md) — Axiomtek AMI Aptio V1.00 BIOS mod pipeline (ROM + AFUEFI ISO).
- [`firmware/megaracsp-bmc/`](firmware/megaracsp-bmc/README.md) — Axiomtek MegaRAC SP 2.02.76714 BMC mod pipeline (payload slot, native KVM, `bak2shell`).
- [`research/`](research/README.md) — unpromoted experiments (`bios-state-lab`, `memory-oc-recovery`, `native-kvm-vmedia`, `memtimings`).

Contributor and agent rules: [`AGENTS.md`](AGENTS.md).
