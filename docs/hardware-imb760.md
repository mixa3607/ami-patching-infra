# Axiomtek IMB760 / Depo DPC627-A Hardware Reference

Dual-socket LGA4189 P4 (Intel Ice Lake-SP / Whitley) server motherboard.

## Board properties

- BIOS and BMC reside on two separate 32 MiB SPI flash chips (`W25Q256JVFQ`):
  - BIOS chip is near the PCH;
  - BMC chip is near the ASPEED AST2500.
- Memory: RDIMM and LRDIMM supported; UDIMM does not boot on this board.
- Verified with Intel Ice Lake-SP ES 4–6 stepping CPUs (`CPUID 06/6A`, steppings `606A4`/`606A5`/`606A6`).
- Minimum power: 24-pin ATX + two 8-pin EPS CPU connectors.

## Known baseline firmware families

| Component | Baseline | Role in repo |
| --- | --- | --- |
| BIOS | Axiomtek AMI Aptio V1.00 (release 5.21) | `original/` + `extracted/` + `firmware/ami-bios/` |
| BIOS | Depo TianoCore EDK2 v1.0 | `original/` + `extracted/` |
| BMC | Axiomtek AMI MegaRAC SP 2.02.76714 | `original/` + `extracted/` + `firmware/megaracsp-bmc/` |
| BMC | Depo OpenBMC 1.0.1 (DPC627-A) | `original/` + `extracted/` |

Mixing BIOS and BMC families across Axiomtek and Depo is possible physically
(identical 32 MiB SPI chips), but may cause unstable boot or sensor/IPMI issues.

## AMI Aptio BIOS SPI layout (`ami-bios.bin`, 32 MiB)

| Region | Offset | Size | Notes |
| --- | ---: | ---: | --- |
| Intel Descriptor | `0x000000` | `0x001000` | Flash descriptor and access matrix |
| GbE | `0x001000` | `0x002000` | Integrated Ethernet config |
| Intel ME | `0x003000` | `0xFD5000` | Intel ME / IFWI 4.4.3.263 |
| PTT | `0xFD8000` | `0x018000` | Platform Trust Technology |
| DevExp1 | `0xFF0000` | `0x010000` | Empty (`0xFF`) |
| BIOS | `0x1000000` | `0x1000000` | UEFI volumes, NVRAM, microcodes, PEI |

Key BIOS firmware volumes:

| SPI offset | Size | Format | Role |
| ---: | ---: | --- | --- |
| `0x1000000` | `0x080000` | FFSv2 | NVAR store 1 (`FA4974FC-...`) |
| `0x1080000` | `0x080000` | FFSv2 | NVAR store 2 (`FA4974FC-...`) |
| `0x1110000` | `0x9AF000` | FFSv3 | Main DXE/SMM volume (`4F1C52D3-...`, contains nested FFSv2 `5C60F367-...`) |
| `0x1B00000` | `0x100000` | FFSv2 | Intel microcode volume (`39DAA42C-...`) |
| `0x1C00000` | `0x400000` | FFSv2 | PEI/recovery volume (`61C0F511-...`, contains FIT at `0xFFDD9B80`) |

## Flashing and recovery

- **Hardware SPI programmer (3.3 V SOIC clip, power disconnected)**: works for
  both BIOS and BMC without desoldering and is the primary recovery method.
  Ensure CH341A or similar programmers are modded to 3.3 V before attaching.
- **BIOS software flash (`AfuEfix64.efi` in UEFI Shell)**: works for AMI Aptio
  BIOS only (not EDK2). Never flash BIOS through BMC — SPI lines from BMC to
  BIOS flash are not routed on this board.
- **BMC software flash (ASPEED iRMP SoC Flash from host OS)**: works even when
  the stock BMC firmware does not boot. Verify DHCP and IPMI channel 1 MAC after
  flashing.

## Reference documentation (external)

Board manuals and datasheets hosted on `static.arkprojects.space`:

- `https://static.arkprojects.space/public-data/wiki/Axiomtek-IMB760/docs/IMB760-User-Manual-VA1_06-02-2022.pdf`
- `https://static.arkprojects.space/public-data/wiki/Axiomtek-IMB760/docs/AST2500-Software-Programming-Guide.pdf`
- `https://static.arkprojects.space/public-data/wiki/Axiomtek-IMB760/docs/W25Q256JV-SPI-RevQ-02072025-Plus.pdf`
- `https://static.arkprojects.space/public-data/wiki/Axiomtek-IMB760/docs/Manual_Depo_BIOS_DPC627-A.pdf`
- `https://static.arkprojects.space/public-data/wiki/Axiomtek-IMB760/docs/Manual_Depo_BMC_DPC627-A.pdf`
