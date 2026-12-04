# syntax=docker/dockerfile:1.7
FROM ubuntu:24.04 AS extract

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates \
        python3-pip \
        squashfs-tools \
    && python3 -m pip install --break-system-packages --no-cache-dir jefferson \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
COPY --from=parts / /work/partitions/

RUN mkdir -p /out/fs/40_rw-fs \
    && unsquashfs -no-xattrs -d /out/fs/30_ro-fs /work/partitions/30_ro-fs.bin \
    && if tr -d '\377' < /work/partitions/40_rw-fs.bin | head -c 1 | grep -q .; then \
         jefferson -d /out/fs/40_rw-fs /work/partitions/40_rw-fs.bin; \
       fi \
    && chmod -R u+rwX /out/fs

FROM scratch AS artifact
COPY --from=extract /out/fs /fs
