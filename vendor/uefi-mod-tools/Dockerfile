# syntax=docker/dockerfile:1.7
FROM mcr.microsoft.com/dotnet/sdk:10.0-noble-aot AS build

WORKDIR /src
COPY sources/ /src/

RUN dotnet publish -c Release -r linux-x64 -o /out /src/src/ArkProjects.UefiModTools \
    && rm -f /out/*.pdb /out/*.dbg

FROM scratch AS artifact
COPY --from=build /out/uefi-mod-tools /uefi-mod-tools
