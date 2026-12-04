# Extracted Depo OpenBMC

Extracts `original/files/openbmc.bin` into gitignored `output/`:

- `output/partitions/` — SPI partitions split according to [`partitions.json`](partitions.json).
- `output/fs/` — unpacked `30_ro-fs.bin` (SquashFS) and `40_rw-fs.bin` (JFFS2) via Docker.

## Usage

```bash
./extracted/openbmc/extract.sh
```
