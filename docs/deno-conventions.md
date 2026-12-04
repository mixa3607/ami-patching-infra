# Deno conventions

## Workspace and dependencies

All repository-owned supported Deno tools live in one Deno workspace under
[`tools/deno/`](../tools/deno/README.md), sharing pinned imports, formatting
rules, and one frozen lockfile in [`tools/deno/deno.json`](../tools/deno/deno.json).
Experiments under `research/` reuse that workspace configuration via
`--config ../../tools/deno/deno.json` instead of maintaining separate lockfiles.

Prefer `@std/*` and accepted packages over `node:*` shims or handwritten
reimplementations:

| Purpose | Library |
| --- | --- |
| Tests (only where a component needs them) | `Deno.test` + `jsr:@std/assert` |
| Command-line argument parsing | `jsr:@std/cli/parse-args` |
| Path manipulation | `jsr:@std/path` |
| Filesystem traversal and helpers | `jsr:@std/fs` |
| YAML parsing and serialization | `jsr:@std/yaml` |
| Cryptographic hashing | `jsr:@std/crypto` / Web `crypto.subtle` |
| Schema validation | `npm:zod` |

## CLI and configuration

- Validate every YAML/JSON input with strict `zod` schemas before touching
  firmware images.
- Keep tool wrappers under `tools/deno/lib/` so pipeline stages compose typed
  wrappers rather than assembling raw CLI argument lists inline.
- Keep diagnostic output human-readable and fail fast with the underlying tool
  stderr when an external command exits non-zero.
- Never hardcode host-specific absolute paths; resolve paths from repository
  root or explicit CLI arguments.
