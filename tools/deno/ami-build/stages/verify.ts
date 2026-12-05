import { join } from '@std/path';
import { bytesEqual, runUefiModTools, type Stage } from '@imb760/lib';
import { z } from 'zod';
import { UefiToolNe } from '../tools/uefitool-ne.ts';
import type { BuildContext } from '../types.ts';

const fitMapSchema = z.object({
  entries: z.array(
    z.object({
      entry: z.object({ type: z.string().min(1) }).passthrough(),
    }).passthrough(),
  ),
}).passthrough();

export class VerifyStage implements Stage<BuildContext> {
  readonly name = 'verify';
  readonly dependencies = ['rollback'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('verify requires a completed ROM build');

    const romPath = context.currentRom;
    const workDir = join(context.buildDir, 'work/verify');
    console.log(`Verifying built ROM invariants: ${romPath}`);

    const inputSize = (await Deno.stat(context.inputRom)).size;
    const builtRom = await Deno.readFile(romPath);
    if (builtRom.length !== inputSize) {
      throw new Error(`Built ROM size mismatch: expected ${inputSize}, got ${builtRom.length}`);
    }

    // 1. Reconstructed UEFI tree parses cleanly via uefitool-ne-cli and hardware x86 FIT pointer
    //    at 0xFFFFFFC0 (SPI 0x01FFFFC0) points directly to "_FIT_   " at the exact FIT file body.
    const reader = new UefiToolNe(context);
    const resolvedFit = await reader.resolvePaths(romPath, join(workDir, 'inspect.json'), [
      { name: 'fit', path: context.profile.microcodes.fitPath },
    ]);
    const fitPtr = new DataView(builtRom.buffer, builtRom.byteOffset + 0x01ffffc0, 4).getUint32(0, true);
    const fitSpiOff = (fitPtr - 0xfe000000) >>> 0;
    const fitSig = fitSpiOff + 8 <= builtRom.length
      ? new TextDecoder().decode(builtRom.subarray(fitSpiOff, fitSpiOff + 8))
      : '';
    if (fitSig !== '_FIT_   ') {
      throw new Error(
        `Hardware FIT pointer at 0x01FFFFC0 (0x${fitPtr.toString(16)} -> SPI 0x${
          fitSpiOff.toString(16)
        }) does not point to "_FIT_   " (found ${JSON.stringify(fitSig)})`,
      );
    }
    const fitEntity = resolvedFit.get('fit')!;
    const fitBodyOff = fitEntity.offset + fitEntity.headerSize;
    if (fitBodyOff !== fitSpiOff) {
      throw new Error(
        `FIT table moved to SPI 0x${fitBodyOff.toString(16)} but 0x01FFFFC0 points to 0x${fitSpiOff.toString(16)}`,
      );
    }

    // 2. Every configured NVRAM range is fully erased (0xFF).
    for (const entryId of context.profile.nvramErase.entryIds) {
      const match = /^[^:]+:0x([0-9a-fA-F]+):0x([0-9a-fA-F]+)$/.exec(entryId);
      if (!match) continue;
      const offset = Number.parseInt(match[1], 16);
      const size = Number.parseInt(match[2], 16);
      for (let i = offset; i < offset + size; i++) {
        if (builtRom[i] !== 0xff) {
          throw new Error(`NVRAM range ${entryId} is not fully erased at offset 0x${i.toString(16)}`);
        }
      }
    }

    // 3. FIT references the exact configured number of microcodes; bridge and rollback PEI/DXE are injected cleanly.
    const extractedFit = join(workDir, 'fit.bin');
    const extractedBridge = join(workDir, 'bridge.efi');
    const extractedRollbackDxe = join(workDir, 'rollback-dxe.efi');
    const extractedRollbackPei = join(workDir, 'rollback-pei.efi');
    const extractedRollbackDepex = join(workDir, 'rollback-pei.depex');
    await reader.extract(romPath, workDir, [
      { path: context.profile.microcodes.fitPath, output: extractedFit, mode: 'body' },
      { path: context.profile.bridge.firmwarePath, output: extractedBridge, mode: 'body' },
      { path: context.profile.rollback.dxeFirmwarePath, output: extractedRollbackDxe, mode: 'body' },
      { path: context.profile.rollback.peiFirmwarePath, output: extractedRollbackPei, mode: 'body' },
      { path: context.profile.rollback.peiDepexPath, output: extractedRollbackDepex, mode: 'body' },
    ]);

    const fitMapPath = join(workDir, 'fit.map.json');
    await runUefiModTools(context.repoRoot, ['uefi', 'fit', 'map', '--input', extractedFit, '--output', fitMapPath]);
    const fitMap = fitMapSchema.parse(JSON.parse(await Deno.readTextFile(fitMapPath)));
    const mcodeEntries = fitMap.entries.filter((e) => e.entry.type === 'MicrocodeUpdateEntry');
    if (mcodeEntries.length !== context.profile.microcodes.files.length) {
      throw new Error(
        `FIT microcode count mismatch: expected ${context.profile.microcodes.files.length}, got ${mcodeEntries.length}`,
      );
    }

    const builtBridge = join(context.buildDir, 'work/bridge/component', context.profile.bridge.efi);
    const builtRollbackDxe = join(context.buildDir, 'work/rollback/component', context.profile.rollback.dxeEfi);
    const builtRollbackPei = join(context.buildDir, 'work/rollback/component', context.profile.rollback.peiFlatEfi);
    const builtRollbackDepex = join(context.buildDir, 'work/rollback/pei.depex');
    const [
      expectedBridgeBytes,
      actualBridgeBytes,
      expectedRollbackDxeBytes,
      actualRollbackDxeBytes,
      expectedRollbackPeiBytes,
      actualRollbackPeiBytes,
      expectedDepexBytes,
      actualDepexBytes,
    ] = await Promise.all([
      Deno.readFile(builtBridge),
      Deno.readFile(extractedBridge),
      Deno.readFile(builtRollbackDxe),
      Deno.readFile(extractedRollbackDxe),
      Deno.readFile(builtRollbackPei),
      Deno.readFile(extractedRollbackPei),
      Deno.readFile(builtRollbackDepex),
      Deno.readFile(extractedRollbackDepex),
    ]);
    if (!bytesEqual(expectedBridgeBytes, actualBridgeBytes)) {
      throw new Error('Injected BiosStateLabBridge PE32 body does not match compiled EFI');
    }
    if (!bytesEqual(expectedRollbackDxeBytes, actualRollbackDxeBytes)) {
      throw new Error('Injected BiosStateRollbackDxe PE32 body does not match compiled EFI');
    }
    // PEI PE32 is rebased in place by UEFITool OE to its XIP flash address, so verify size & MZ header.
    if (
      actualRollbackPeiBytes.length !== expectedRollbackPeiBytes.length ||
      actualRollbackPeiBytes[0] !== 0x4d ||
      actualRollbackPeiBytes[1] !== 0x5a
    ) {
      throw new Error('Injected BiosStateRollbackPei PE32 body failed size/MZ invariant');
    }
    if (!bytesEqual(expectedDepexBytes, actualDepexBytes)) {
      throw new Error('Injected BiosStateRollbackPei depex body does not match expected ReadOnlyVariable2 depex');
    }

    console.log(
      'Verified ROM invariants (size, UEFI tree, erased NVRAM, FIT microcodes, DXE bridge, PEI/DXE rollback).',
    );
    return romPath;
  }
}
