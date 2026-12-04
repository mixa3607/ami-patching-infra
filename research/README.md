# Research

Quarantine for unpromoted experiments, investigations, and prototypes.
Supported workflows under `firmware/` and `tools/` must never depend on files
here.

- [`bios-state-lab/`](bios-state-lab/README.md) — Linux CLI for building IFR registries, snapshotting EFI variables, evaluating static IFR conditions, and talking to `BiosStateLabBridgeDxe`.
- [`megaracsp-client/`](megaracsp-client/README.md) — legacy Python client for MegaRAC SP stock WebUI `config.bak` download/upload.
- [`memory-oc-recovery/`](memory-oc-recovery/README.md) — PEI/DXE auto-rollback prototype for failed memory overclock boots and notes on AMI NVAR store / `StdDefaults` precedence.
- [`native-kvm-vmedia/`](native-kvm-vmedia/README.md) — prototype native Virtual Media HTTP API and noVNC toolbar controls for MegaRAC SP `native-kvm`.
- [`memtimings/`](memtimings/README.md) — Ice Lake-SP IMC timing reader prototypes (`read_timings.py`, `MemTimingsApp`, `MemTimingDxe`).
