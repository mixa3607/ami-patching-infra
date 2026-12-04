# syntax=docker/dockerfile:1.7
FROM ubuntu:24.04 AS build

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        cmake \
        ninja-build \
        zlib1g-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
COPY sources/ /work/cli/
COPY --from=uefitool / /work/uefitool-ne/

RUN cmake -S /work/cli -B /work/build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DUEFITOOL_SOURCES=/work/uefitool-ne \
    && cmake --build /work/build \
    && strip /work/build/uefitool-ne-cli

FROM scratch AS artifact
COPY --from=build /work/build/uefitool-ne-cli /uefitool-ne-cli
