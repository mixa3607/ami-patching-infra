# Memory OC Auto-Recovery (Research)

Evacuated from legacy branch `feature/bios-memory-oc-recovery`.

Contains:

- [`MEMORY_OC_RECOVERY.md`](MEMORY_OC_RECOVERY.md) — detailed notes (in Russian) on why AMI NVAR live stores (`0x1000000`/`0x1080000` + `StdDefaults`) override external defaults (`AF516361`/`9221315B`), IFR flags, and `AMITSESetupData` until erased.
- [`bios-state-rollback/`](bios-state-rollback/README.md) — PEI/DXE prototype (`BiosStateRollbackPei.c` + `BiosStateRollbackDxe.c`) intended to roll back setup variables to the last known-good snapshot after 3 failed memory-training boots.

Status: unpromoted. Before promotion, port integration to the `firmware/ami-bios/` Deno pipeline and verify on hardware.
