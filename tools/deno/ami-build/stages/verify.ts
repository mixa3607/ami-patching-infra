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
  readonly dependencies = ['bridge'] as const;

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

    // 1. Reconstructed UEFI tree parses cleanly via uefitool-ne-cli.
    const reader = new UefiToolNe(context);
    await reader.inspect(romPath, join(workDir, 'inspect.json'));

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

    // 3. FIT references the exact configured number of microcodes and bridge PE32 matches built EFI.
    const extractedFit = join(workDir, 'fit.bin');
    const extractedBridge = join(workDir, 'bridge.efi');
    await reader.extract(romPath, workDir, [
      { path: context.profile.microcodes.fitPath, output: extractedFit, mode: 'body' },
      { path: context.profile.bridge.firmwarePath, output: extractedBridge, mode: 'body' },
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
    const [expectedBridgeBytes, actualBridgeBytes] = await Promise.all([
      Deno.readFile(builtBridge),
      Deno.readFile(extractedBridge),
    ]);
    if (!bytesEqual(expectedBridgeBytes, actualBridgeBytes)) {
      throw new Error('Injected BiosStateLabBridge PE32 body does not match compiled EFI');
    }

    console.log('Verified ROM invariants (size, UEFI tree, erased NVRAM, FIT microcodes, DXE bridge).');
    return romPath;
  }
}
