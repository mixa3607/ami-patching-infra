# Native KVM Virtual Media API (Research)

Evacuated from legacy branch `feature/native-kvm-vmedia-api` (stripped of IDA
databases and local MAC overrides).

Contains:

- [`src/`](src/) — standalone C sources (`vmedia_helper.c`, `vmedia_helper_start.S`, `vmedia_http.c`, `vmedia_http.h`, `http_response.c`, `http_response.h`) and noVNC toolbar icon (`media.svg`).
- [`integration.patch`](integration.patch) — diff against the older `native-kvm` tree showing how `ami-kvm-server.c`, `Makefile`, and `vendor/novnc` wired up remote media controls.

Status: superseded/promoted by native iUSB Virtual Media in [`firmware/megaracsp-bmc/native-kvm/`](../../firmware/megaracsp-bmc/native-kvm/); this directory is kept as historical prototype reference.
