# Deno Tools Workspace

Single Deno workspace for repository-owned TypeScript tools, sharing pinned imports and one frozen lockfile in
[`deno.json`](deno.json). Conventions live in [`docs/deno-conventions.md`](../../docs/deno-conventions.md).

Components:

- `lib/` (`@imb760/lib`) — shared process runner, SHA-256 helpers, stage DAG planner, and `uefi-mod-tools` invoker.
- `ami-build/` (`@imb760/ami-build`) — Axiomtek IMB760 AMI Aptio BIOS build pipeline (`deno task ami:build`).
- `megaracsp-build/` (`@imb760/megaracsp-build`) — Axiomtek IMB760 MegaRAC SP BMC SPI assembly and verification pipeline
  (`deno task megaracsp:build`).
- `lab/` (`@imb760/lab`) — Home Assistant smart-plug AC power control CLI (`deno task lab:power status|on|off|cycle`).

## Verification

From this directory:

```bash
deno task check
deno task test
deno task lint
deno task fmt:check
```
