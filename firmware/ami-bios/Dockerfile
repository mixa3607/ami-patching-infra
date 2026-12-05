# syntax=docker/dockerfile:1.7
FROM denoland/deno:bin-2.9.6 AS deno

FROM ubuntu:24.04 AS build

ENV DEBIAN_FRONTEND=noninteractive
COPY --from=deno /deno /usr/local/bin/deno
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        ca-certificates \
        clang \
        fontconfig \
        fonts-dejavu-core \
        imagemagick \
        libdouble-conversion3 \
        libglib2.0-0t64 \
        libicu74 \
        libpcre2-16-0 \
        libpcre2-8-0 \
        libqt5core5t64 \
        libzstd1 \
        lld \
        make \
        xorriso \
        zlib1g \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace

COPY --from=ne_cli / /workspace/tools/uefitool-ne-cli/install/
COPY --from=oe_cli / /workspace/tools/uefitool-oe-cli/install/
COPY --from=ifrextractor / /workspace/vendor/ifrextractor/install/
COPY --from=uefi_mod_tools / /workspace/vendor/uefi-mod-tools/install/
COPY --from=mcodes / /workspace/vendor/cpumicrocodes/install/lga4189/
COPY --from=orig /ami-bios.bin /AfuEfix64.efi /workspace/original/files/

COPY --from=deno_ws / /workspace/tools/deno/
RUN cd /workspace/tools/deno && deno cache ami-build/build.ts

COPY . /workspace/firmware/ami-bios/

ARG REPO_GIT_REF=build

RUN cd /workspace/tools/deno \
    && REPO_GIT_REF="$REPO_GIT_REF" deno task ami:build

FROM scratch AS artifact
COPY --from=build /workspace/firmware/ami-bios/build/*/IMB760_BIOS_AMI_mixa3607_mod-*.rom /
COPY --from=build /workspace/firmware/ami-bios/build/*/IMB760_BIOS_AMI_mixa3607_mod-*.iso /
COPY --from=build /workspace/firmware/ami-bios/build/*/manifest.json /
