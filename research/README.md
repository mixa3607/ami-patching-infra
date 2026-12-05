# Research

Quarantine for unpromoted experiments, investigations, and prototypes.
Supported workflows under `firmware/` and `tools/` must never depend on files
here.

- [`bios-agent-automation-plan/`](bios-agent-automation-plan/README.md) — technical audit and 5-phase roadmap for autonomous BIOS tuning, live Ice Lake-SP IMC timings, pre-memory reset/rollback, OrangePi SPI+UART rig, and Stepping-0 bringup.
- [`bios-flash-from-bmc/`](bios-flash-from-bmc/README.md) — hardware and firmware reconnaissance proving AST2500 has no SPI path to the host BIOS flash on IMB760.
- [`bios-state-lab/`](bios-state-lab/README.md) — Linux CLI for building IFR registries, snapshotting EFI variables, evaluating static IFR conditions, and talking to `BiosStateLabBridgeDxe`.
- [`bmc-flashing-lxflash/`](bmc-flashing-lxflash/README.md) — verified host-side `socflash_x64` BMC flashing procedure, timings, and non-interactive SSH pitfalls.
- [`cpu-overclocking-undervolt/`](cpu-overclocking-undervolt/README.md) — IDA Pro BIOS/BMC audit, live Ice Lake-SP ES `606A5` tuning (`MWAIT+C6`, `SSC=Off`, fixed 2.4 GHz Mesh, per-core + Mesh `MSR 0x150` FIVR undervolt), host/BMC I2C & VRM telemetry investigation, and optimization roadmap.
- [`ddr4-overclocking-tuning/`](ddr4-overclocking-tuning/README.md) — empirical DDR4 overclocking & timing tuning on IMB760 (2×16 GiB Samsung 2133P D-die → DDR4-3000 `18-19-19-48 1N`, `tREFI=24000`, `tRFC=320`, +45% BW / -12 ns latency, 0 ECC/APEI errors) plus IDA Pro diagnosis of the `NvramPei` `0x4f` rollback fix.
- [`megaracsp-client/`](megaracsp-client/README.md) — legacy Python client for MegaRAC SP stock WebUI `config.bak` download/upload.
- [`megaracsp-vmedia-architecture/`](megaracsp-vmedia-architecture/README.md) — IDA Pro reverse-engineering of MegaRAC SP Virtual Media (`rmedia`, `libvmedia`, `libmediaredir`, `{cd,hd}serverapp`, `libifc`, kernel CIFS/NFS) and stock UI instability root causes.
- [`memory-oc-recovery/`](memory-oc-recovery/README.md) — archived PEI/DXE auto-rollback prototype and notes on AMI NVAR store / `StdDefaults` precedence (promoted into `firmware/ami-bios/components/bios-state-rollback/` and `bios-state-lab-bridge/`).
- [`native-kvm-vmedia/`](native-kvm-vmedia/README.md) — archived early Virtual Media HTTP API prototype for `native-kvm` (superseded by native iUSB Virtual Media in `firmware/megaracsp-bmc/native-kvm/server/vmedia*.c`).
- [`memtimings/`](memtimings/README.md) — archived Ice Lake-SP IMC timing reader prototypes (`read_timings.py`, `MemTimingsApp`, `MemTimingDxe`; promoted into `tools/deno/lab/timings.ts`).
