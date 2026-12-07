# Deployed Production Host BIOS Profiles

Per-host records of the exact BIOS NVRAM settings and OS runtime tuning deployed to production IMB760 servers (`prod02`, future `prod03`, etc.). The lab test stand is intentionally excluded.

> [!NOTE]
> Never store IPs, FQDNs, MAC addresses, credentials, or Home Assistant tokens here. Keep host connectivity in gitignored `docs/lab-hosts.local*.yaml` profiles and reference only logical host names (`prod02`, `prod03`).

## Hosts

| Host | CPU | Memory | GPUs / Storage | Deployed BIOS & Tuning | Profile |
| --- | --- | --- | --- | --- | --- |
| `prod02` | 2× Ice Lake-SP ES `606A6` (2×38C = 76C, `HT=Off`) | 256 GiB Mixed Hynix @ **DDR4-2800 `17-18-18-45 1N`** (`tRFC=364/490`, `tREFI=24000`) | 2× RTX 5060 Ti + 4× AMD MI50 32GB + 4× Netac NVMe RAID5 + ConnectX-3 Pro | `20a32d4` (`0x0D000280`), C6+SSC Off+Prefetchers, Fan PWM `140`, FIVR `-100/-90/-75 mV` (`imb760-tune.service`, disabled) | [`prod02.md`](prod02.md) |
