# BiosStateLabBridgeDxe

Runtime DXE bridge and rollback manager injected into the AMI Aptio BIOS.
At DXE dispatch it:

1. **Manages rollback snapshots** in coordination with
   [`BiosStateRollbackPei`](../bios-state-rollback/) via upper CMOS (`0x72`/`0x73`,
   registers `0x78..0x7B`): records an immutable factory snapshot on first clean
   boot, refreshes the golden snapshot before untested edits, restores
   golden/factory snapshots when requested by PEI, and clears the boot-failure
   watchdog.
2. **Applies `BiosStateLabRequest`** under GUID
   `3f143cec-91e2-4b9a-90f3-ce93556a1d42`. A request contains allowlisted
   `(GUID, UTF-16 variable name, offset, bytes)` edits and optional reset flags
   (`AUTO_RESET` / `AUTO_WARM_RESET`). The bridge reads each original variable,
   applies the requested byte ranges, writes it back with its original
   attributes, publishes `BiosStateLabResult`, and deletes the request.
3. **Publishes `BiosStateLabState`** (`BSLSTATE` header + entries: `EFI_GUID`,
   attributes, UTF-16 name byte length, payload byte length, EFI status,
   UTF-16 name, payload) with runtime attributes `0x7`. Failed reads are
   retained with their EFI status.
4. **Optionally resets immediately** when `AUTO_RESET` or `AUTO_WARM_RESET` was
   requested, using `RuntimeServices->ResetSystem` with an Intel PCH `0xCF9`
   reset fallback if dispatched before `ResetSystemRuntimeDxe`.

Build and inject into a ROM from the repository root with:

```sh
deno task --cwd tools/deno ami:build --stages bridge --input INPUT_ROM --build-dir BUILD_DIR
```

The builder replaces the PE32 section of `AmiRedFishApi`
(`D4395796-6F4C-4C6B-B9D1-92DAA7199A84`) with the bridge. The current BMC has
no Redfish service, so this removes an unused firmware API rather than a POST
or recovery feature. It is not a standalone UEFI Shell app.
UEFIReplace warns that an unrelated non-empty pad-file changes when this FV is
rewritten; flash only using the established recovery-capable procedure.
