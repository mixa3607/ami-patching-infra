# syntax=docker/dockerfile:1.7
FROM ubuntu:24.04 AS extract

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates \
        python3-pip \
        util-linux \
    && python3 -m pip install --break-system-packages --no-cache-dir jefferson \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
COPY --from=parts / /work/partitions/

RUN mkdir -p /out/fs \
    && fsck.cramfs --extract=/out/fs/50_root /work/partitions/50_root.cramfs \
    && fsck.cramfs --extract=/out/fs/70_web-data /work/partitions/70_web-data.cramfs \
    && jefferson -d /out/fs/20_conf-main /work/partitions/20_conf-main.bin \
    && jefferson -d /out/fs/30_conf-backup /work/partitions/30_conf-backup.bin \
    && jefferson -d /out/fs/40_conf-failsafe /work/partitions/40_conf-failsafe.bin \
    && mkdir -p /out/fs/60_uimage \
    && dd if=/work/partitions/60_uimage.bin of=/out/fs/60_uimage/kernel.bin bs=64 skip=1 status=none \
    && chmod -R u+rwX /out/fs

FROM scratch AS artifact
COPY --from=extract /out/fs /fs
