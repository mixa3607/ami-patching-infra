# Ice Lake-SP Memory Timings (Research)

Evacuated from legacy branch `feature/memtimings-app` (sources only; compiled
`.efi`/`.ffs`/`.obj` artifacts removed).

Contains:

- [`read_timings.py`](read_timings.py) — Linux script for reading live IMC timing registers.
- [`MemTimingsApp/`](MemTimingsApp/) — standalone UEFI Shell and Linux C probes targeting Ice Lake-SP IMC PCI functions (`ff:1e.0..7`) and SMBIOS Type 17 tables.
- [`MemTimingDxe/`](MemTimingDxe/) — experimental DXE driver prototype.

Status: archived research (live IMC timing reader promoted into [`tools/deno/lab/timings.ts`](../../tools/deno/lab/timings.ts), `deno task lab:timings`).
