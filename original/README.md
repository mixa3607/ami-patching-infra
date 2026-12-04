# Original Baseline Artifacts

Immutable baseline firmware dumps and `AfuEfix64.efi` for Axiomtek IMB760 /
Depo DPC627-A. Files under `files/` stay out of Git and are verified against
[`manifest.json`](manifest.json).

## Usage

Download all missing baseline files from their pinned URLs and verify them:

```bash
./original/fetch.sh
```

Verify all files (size, SHA-256, no symlinks or extra files):

```bash
./original/check.sh
```

Verify a specific subset (used by individual extraction/build scripts):

```bash
./original/check.sh ami-bios.bin AfuEfix64.efi
```

## Notes

- `openbmc.bin` uses the sanitized Depo OpenBMC 1.0.1 dump (`mod-F1`, stock
  U-Boot/kernel/ro-fs with placeholder MAC `de:ad:be:ee:ee:ef` and erased
  `rw-fs`).
- `AMIBCP` is intentionally excluded — it is a manual Windows GUI tool not used
  by any automated extraction or build.
