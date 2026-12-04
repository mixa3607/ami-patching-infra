# Extracted Firmware Datasets

Reproducible extraction recipes for all four IMB760 baseline firmwares.
Every `extract.sh` verifies its baseline input via `original/check.sh`, refuses
to overwrite an existing `output/` directory, and leaves `output/` out of Git.

- [`ami-bios/`](ami-bios/README.md) — Axiomtek AMI Aptio V1.00 BIOS (`inspect.json`, `UEFIExtract` dump, and IFR extraction).
- [`edk2-bios/`](edk2-bios/README.md) — Depo TianoCore EDK2 v1.0 BIOS (`inspect.json`, `UEFIExtract` dump, and SPI partition split).
- [`megaracsp-bmc/`](megaracsp-bmc/README.md) — Axiomtek MegaRAC SP 2.02.76714 BMC (SPI split + CramFS/JFFS2/uImage unpack).
- [`openbmc/`](openbmc/README.md) — Depo OpenBMC 1.0.1 BMC (SPI split + SquashFS/JFFS2 unpack).
