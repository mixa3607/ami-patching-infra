# Extracted EDK2 BIOS

Extracts `original/files/edk2-bios.bin` (Depo TianoCore EDK2 v1.0) into
gitignored `output/`:

- `output/inspect.json` — normalized UEFI tree (`uefitool-ne-cli inspect --add-paths`).
- `output/edk2-bios.bin.dump/` + `.report.txt` + `.guids.csv` — full `UEFIExtract` dump.
- `output/partitions/` — SPI ranges split according to [`partitions-table.json`](partitions-table.json).

## Usage

```bash
./extracted/edk2-bios/extract.sh
```
