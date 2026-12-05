# IMB760 AMI Aptio BIOS

Modded Axiomtek IMB760 AMI Aptio V1.00 BIOS build driven by
[`profile.yaml`](profile.yaml) and [`tools/deno/ami-build`](../../tools/deno/README.md).

## Pipeline stages

`prepare` -> `dmi` -> `logos` -> `nvar-defaults` -> `setup-data` -> `sct` ->
`nvram-erase` -> `mcodes` -> `bridge` -> `rollback` -> `verify` -> `export-bin` -> `export-iso`.

## Build

Ensure baseline files (`ami-bios.bin`, `AfuEfix64.efi`), vendor tools, and
`uefitool-{ne,oe}-cli` are installed, then run:

```bash
./firmware/ami-bios/build.sh
```

Override the version label explicitly with `REPO_GIT_REF=local-test ./firmware/ami-bios/build.sh`.
Outputs are written to `firmware/ami-bios/build/<version>/`:

- `IMB760_BIOS_AMI_mixa3607_mod-<version>.rom`
- `IMB760_BIOS_AMI_mixa3607_mod-<version>.iso` (contains the ROM and `iso/AfuEfix64.efi`)
- `manifest.json` (SHA-256 of every stage checkpoint and final artifact)

## Components

- [`patches/`](patches/) — NVAR defaults, SetupData, and SCT IFR patch documents.
- [`logos/`](logos/) — annotated boot logo BMPs.
- [`components/bios-state-lab-bridge/`](components/bios-state-lab-bridge/README.md) — runtime DXE bridge replacing `AmiRedFishApi` (supports `AUTO_RESET` and golden/factory rollback snapshot management).
- [`components/bios-state-rollback/`](components/bios-state-rollback/) — pre-memory PEI watchdog + IPMI `clear-cmos` reset (`OememPei`, upper CMOS `0x72/0x73` `0x78..0x7B`).
