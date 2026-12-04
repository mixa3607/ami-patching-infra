# syntax=docker/dockerfile:1.7
FROM ubuntu:24.04 AS build

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        cmake \
        ninja-build \
        qtbase5-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /work
COPY sources/ /work/cli/
COPY --from=uefitool / /work/uefitool-oe/

RUN cmake -S /work/cli -B /work/build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DUEFITOOL_SOURCES=/work/uefitool-oe \
    && cmake --build /work/build \
    && strip /work/build/uefitool-oe-cli

FROM scratch AS artifact
COPY --from=build /work/build/uefitool-oe-cli /uefitool-oe-cli
