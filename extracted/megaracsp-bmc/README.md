# Extracted MegaRAC SP BMC

Extracts `original/files/megaracsp-bmc.bin` into gitignored `output/`:

- `output/partitions/` — SPI partitions split according to [`partitions.json`](partitions.json).
- `output/fs/` — unpacked `50_root.cramfs`, `70_web-data.cramfs`, `20_conf-main.bin`, `30_conf-backup.bin`, `40_conf-failsafe.bin`, and `60_uimage` payload (unpacked in Docker so host `jefferson`/`cramfsck` are not required).

## Usage

```bash
./extracted/megaracsp-bmc/extract.sh
```
