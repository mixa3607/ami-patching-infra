import { join } from 'node:path';
import { z } from 'zod';
import type { BuildContext } from '../types.ts';
import { requireFile } from './command.ts';
import { UefiModTool } from './uefi-mod-tools.ts';

const fitMapSchema = z.object({
  entries: z.array(
    z.object({
      id: z.string().min(1),
      entry: z.object({ type: z.string().min(1) }).passthrough(),
    }).passthrough(),
  ),
}).passthrough();

export interface PatchedMicrocodeArtifacts {
  container: string;
  fit: string;
}

export class MicrocodeTool extends UefiModTool {
  constructor(context: BuildContext) {
    super(context);
  }

  async patch(
    containerInput: string,
    fitInput: string,
    microcodeFiles: readonly string[],
    baseAddress: number,
    workDir: string,
  ): Promise<PatchedMicrocodeArtifacts> {
    const containerOutput = join(workDir, 'container.patched.bin');
    const fitMap = join(workDir, 'fit.map.json');
    const fitPatch = join(workDir, 'fit.patch.json');
    const fitOutput = join(workDir, 'fit.patched.bin');
    await Deno.mkdir(workDir, { recursive: true });

    const microcodes: Uint8Array[] = [];
    for (const file of microcodeFiles) {
      await requireFile(file, 'microcode');
      microcodes.push(await Deno.readFile(file));
    }
    const container = await Deno.readFile(containerInput);
    if (container.length <= 16) {
      throw new Error('Microcode container is too small to reserve its 16-byte tail');
    }
    const usableSize = container.length - 16;
    const totalSize = microcodes.reduce((total, microcode) => total + microcode.length, 0);
    if (totalSize > usableSize) {
      throw new Error(
        `Microcodes need ${hex(totalSize)}, container has ${hex(usableSize)} usable bytes`,
      );
    }

    container.fill(0xff, 0, usableSize);
    let position = 0;
    for (const microcode of microcodes) {
      container.set(microcode, position);
      position += microcode.length;
    }
    await Deno.writeFile(containerOutput, container);

    await this.invoke(['uefi', 'fit', 'map', '--input', fitInput, '--output', fitMap]);
    const map = fitMapSchema.parse(JSON.parse(await Deno.readTextFile(fitMap)));
    const oldMicrocodes = map.entries.filter((entry) => entry.entry.type === 'MicrocodeUpdateEntry');
    const slots = [
      ...oldMicrocodes,
      ...map.entries.filter((entry) => entry.entry.type === 'UnusedEntry'),
    ];
    if (slots.length < microcodes.length) {
      throw new Error(
        `FIT has ${slots.length} usable microcode slots but needs ${microcodes.length}`,
      );
    }

    const operations: unknown[] = oldMicrocodes.map((entry) => ({ kind: 'Clear', id: entry.id }));
    position = 0;
    for (const [index, microcode] of microcodes.entries()) {
      operations.push({
        kind: 'Write',
        id: slots[index].id,
        entry: {
          address: hex(baseAddress + position),
          size: '0x0',
          reserved: 0,
          version: '0x100',
          checksumValidate: false,
          type: 'MicrocodeUpdateEntry',
          checksum: 0,
        },
      });
      position += microcode.length;
    }
    await Deno.writeTextFile(
      fitPatch,
      `${JSON.stringify({ version: 1, type: 'FIT-Patch', operations }, null, 2)}\n`,
    );
    await this.invoke([
      'uefi',
      'fit',
      'apply-patch',
      '--input',
      fitInput,
      '--map',
      fitMap,
      '--patch',
      fitPatch,
      '--output',
      fitOutput,
    ]);
    return { container: containerOutput, fit: fitOutput };
  }
}

function hex(value: number): string {
  if (!Number.isSafeInteger(value) || value < 0) {
    throw new Error(`Invalid hexadecimal value: ${value}`);
  }
  return `0x${value.toString(16).toUpperCase()}`;
}
