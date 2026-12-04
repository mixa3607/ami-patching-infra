# UEFITool NE (A72)

Pinned upstream `LongSoft/UEFITool` (tag `A72`, commit
`5ed01afbd975faf691e4df550ca668f7ce449d89`).

Provides:

- `sources/` — upstream parser sources used to build [`tools/uefitool-ne-cli`](../../tools/uefitool-ne-cli/README.md).
- `install/uefiextract` — `UEFIExtract` Linux x64 binary built in Docker (`ubuntu:24.04`).

## Fetch and build

```bash
./vendor/uefitool-ne/fetch.sh
```

Skips building if `install/uefiextract` and `sources/` already exist.
