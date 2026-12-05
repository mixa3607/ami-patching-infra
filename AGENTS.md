# Repository rules

## Purpose and scope

- This repository is a firmware modding workshop for one fixed board:
  **Axiomtek IMB760 / Depo DPC627-A** (dual-socket LGA4189 P4 Ice Lake-SP,
  two 32 MiB `W25Q256JVFQ` SPI flashes for BIOS and ASPEED AST2500 BMC).
- This board is the only target. Do not add portability layers, board-matrix
  frameworks, or compatibility infrastructure for other motherboards.
- The environment is Linux / WSL with Docker Buildx. Prefer Linux tools.
- Supported build targets are **AMI Aptio BIOS** (`firmware/ami-bios/`) and
  **AMI MegaRAC SP BMC** (`firmware/megaracsp-bmc/`). Depo EDK2 BIOS and Depo
  OpenBMC are tracked only at the `original/` and `extracted/` layers until
  explicitly promoted.

## Structure

- Change the repository structure only when clearly necessary and approved by
  the user. Organize work by owner and purpose, not by language:
  - `original/`: immutable baseline firmware dumps, `AfuEfix64.efi`, manifest
    with upstream URLs and SHA-256 digests, and integrity verification.
  - `vendor/`: third-party tools and microcode repos with pinned reproducible
    acquisition/build recipes (`Dockerfile` + `fetch.sh`). Built outputs stay
    in gitignored `install/`.
  - `extracted/`: reproducible extraction recipes (`extract.sh`) for each
    baseline firmware. Extracted outputs stay in gitignored `output/`.
  - `tools/`: maintained, repository-owned utilities (`uefitool-ne-cli`,
    `uefitool-oe-cli`, unified `tools/deno/` workspace, standalone clients).
  - `firmware/`: supported firmware build recipes, patches, logos, C/UEFI
    components, and Dockerfiles. Build outputs stay in gitignored `build/`.
  - `research/`: quarantine for experiments, investigations, notes, and
    unpromoted prototypes.
  - `docs/`: repository-wide conventions and hardware reference notes.
- Keep temporary files with the component that owns them. Component-specific
  contracts belong in that component's README, not here.

## Research and promotion

- Keep every experiment entirely inside `research/<topic>/` until its viability
  is established on real hardware or explicitly accepted. Its only mandatory
  documentation is a `README.md`.
- Only the user decides when an experiment is promoted into `firmware/` or
  `tools/`.
- Research need not be reproducible. Before promotion, provide reproducible
  scripts; supported workflows under `firmware/` and `tools/` must never depend
  on `research/` files.

## Files, binaries, and write boundaries

- This repository is **public**. Never commit proprietary vendor dumps, leaked
  tools (e.g. `AMIBCP`), IDA databases (`*.i64`, `*.id0`, `*.id1`, `*.id2`,
  `*.nam`, `*.til`), precompiled host binaries, extracted firmware trees, or
  lab credentials/personal MAC addresses.
- Never modify `original/files/`. Read-only integrity checks are allowed. Do
  not edit `original/manifest.json` to make a failing check pass.
- Always agree with the user before regenerating existing `extracted/*/output/`
  or overwriting outputs outside `research/`.
- Discuss before committing more than 10 MB of added or modified files in total
  for a task.

## Languages, dependencies, and execution

- Preferred stacks for repository-owned code are **TypeScript with Deno** and
  **.NET**, plus **C/C++** where required by bare-metal/UEFI/kernel/BMC
  targets. Avoid introducing new Python code when Deno or .NET is equally
  suitable.
- Follow the conventions in [`docs/`](docs/README.md), especially
  [`docs/deno-conventions.md`](docs/deno-conventions.md).
- Supported `vendor/` and `firmware/` recipes must not use floating `latest`
  tags or moving branches like `master`/`main` — specify explicit versions,
  tags, or commits.
- Do not add defensive enterprise flags, unused abstraction layers, or fake
  generalization. Keep pipelines direct and transparent.
- Installing software on the host requires explicit approval. Prefer Docker
  Buildx recipes under `vendor/` and `firmware/`.

## Tests

- Working code plus clear run instructions is a complete deliverable. A
  component does not need tests to be accepted.
- Test only invariants that are expensive to check by hand and costly to break:
  SPI partition bounds, NVRAM erase ranges, unchanged-region preservation,
  patch schema validation, or escaping output paths.
- Never reshape production code for testing: no DI seams, interfaces, injected
  clocks/writers, or test-only flags. Test the real entry point or do not test.

## Git and task boundaries

- Work locally in the current branch. Switch branches, push, or open PRs only
  when requested.
- Commit cleanly when changes form a meaningful update for a fresh clone. Keep
  unrelated changes out of the commit.

## Documentation

- Write repository documentation in English (historical research notes inside
  `research/` may keep their original language).
- Document intent, contracts, and invariants — not file trees, version lists,
  command output dumps, or essays that rot when one file moves.
