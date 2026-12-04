# UEFITool NE CLI

Read-only inspection and manifest-driven extraction CLI wrapping the upstream
parser from [`vendor/uefitool-ne`](../../vendor/uefitool-ne/README.md).

## Build

```bash
./tools/uefitool-ne-cli/build.sh
```

Outputs `tools/uefitool-ne-cli/install/uefitool-ne-cli` (Linux x64, built in
`ubuntu:24.04` via Docker Buildx).

## Usage

```bash
# Inspect firmware tree as normalized JSON (with canonical paths)
./tools/uefitool-ne-cli/install/uefitool-ne-cli inspect original/files/ami-bios.bin --add-paths --pretty --output /tmp/inspect.json

# Extract selected objects according to a JSON/YAML manifest
./tools/uefitool-ne-cli/install/uefitool-ne-cli extract original/files/ami-bios.bin manifest.yaml /tmp/out
```

Manifest paths use ordered segments (`region`, `volume` with `fsGuid`, `file`
with `guid`, `section` with `subtype`, optional zero-based `index`) and
`outputMode: body` or `section`. Unresolved or ambiguous segments fail with a
non-zero exit code.
