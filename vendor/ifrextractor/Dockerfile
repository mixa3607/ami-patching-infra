# syntax=docker/dockerfile:1.7
FROM rust:1.85-slim-bookworm AS build

WORKDIR /src
COPY sources/ /src/

RUN cargo build --release --locked 2>/dev/null || cargo build --release
RUN strip /src/target/release/ifrextractor

FROM scratch AS artifact
COPY --from=build /src/target/release/ifrextractor /ifrextractor
