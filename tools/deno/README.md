# Deno Tools Workspace

Single Deno workspace for repository-owned TypeScript tools, sharing pinned imports and lockfile in
[`deno.json`](deno.json). Conventions live in [`docs/deno-conventions.md`](../../docs/deno-conventions.md).

Components:

- `ami-build/` — Axiomtek IMB760 AMI Aptio BIOS build pipeline.

## Verification

From this directory:

```bash
deno task check
deno task test
deno task lint
deno task fmt:check
```
