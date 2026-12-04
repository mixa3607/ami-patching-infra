# UEFITool OE CLI

Atomic manifest-driven firmware editor (`replace`, `delete`, `insert`) wrapping
the Old Engine from [`vendor/uefitool-oe`](../../vendor/uefitool-oe/README.md).

Use [`uefitool-ne-cli`](../uefitool-ne-cli/README.md) for inspection and
extraction; use this tool only to reconstruct modified images.

## Build

```bash
./tools/uefitool-oe-cli/build.sh
```

Outputs `tools/uefitool-oe-cli/install/uefitool-oe-cli` (Linux x64, built in
`ubuntu:24.04` via Docker Buildx).

## Usage

```bash
./tools/uefitool-oe-cli/install/uefitool-oe-cli apply [--input-dir DIR] IMAGE MANIFEST.yaml OUTPUT_IMAGE
```

`OUTPUT_IMAGE` must not exist. All operations are applied in memory and the
output image is written only if every operation succeeds.
