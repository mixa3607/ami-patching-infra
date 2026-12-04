# Extracted AMI Aptio BIOS

Extracts `original/files/ami-bios.bin` into gitignored `output/`:

- `output/inspect.json` — normalized UEFI tree with canonical paths (`uefitool-ne-cli inspect --add-paths`).
- `output/ami-bios.bin.dump/` + `.report.txt` + `.guids.csv` — full `UEFIExtract` dump.
- `*.uefi.ifr.txt` beside every PE32 section containing HII IFR packages (17 English packages on the baseline dump).

## Usage

```bash
./extracted/ami-bios/extract.sh
```

Requires [`vendor/uefitool-ne`](../../vendor/uefitool-ne/README.md),
[`vendor/ifrextractor`](../../vendor/ifrextractor/README.md), and
[`tools/uefitool-ne-cli`](../../tools/uefitool-ne-cli/README.md).
