# CPU Microcodes (LGA4189 / Ice Lake-SP)

Pinned upstream `platomav/CPUMicrocodes` (commit
`8bdf34aec2052ab12ae017eb21fe395f6329f6c4`).

Because `CPUMicrocodes` replaces older stepping revisions in HEAD,
`fetch.sh` clones the full Git history up to the pinned commit and extracts
every historical `Intel/cpu606A*.bin` microcode (LGA4189 Ice Lake-SP, including
ES steppings `606A0`/`606A4`/`606A5` and production `606A6`) into
`install/lga4189/`.

## Fetch and extract

```bash
./vendor/cpumicrocodes/fetch.sh
```
