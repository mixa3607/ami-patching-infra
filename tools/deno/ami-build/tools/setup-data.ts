import { join } from '@std/path';
import { requireFile, runUefiModTools } from '@imb760/lib';
import { z } from 'zod';
import type { BuildContext } from '../types.ts';

const patchSchema = z.object({
  version: z.number().int(),
  type: z.literal('AMI-SetupData-Patch'),
  questions: z.array(z.unknown()),
}).passthrough();

export interface SetupDataPatch {
  form: string;
  ifr: string;
  patch: string;
}

export class SetupDataTool {
  constructor(private readonly context: BuildContext) {}

  async hasChanges(patch: string): Promise<boolean> {
    await requireFile(patch, 'SetupData patch');
    const document = patchSchema.parse(JSON.parse(await Deno.readTextFile(patch)));
    return document.questions.length > 0;
  }

  async applyPatches(
    input: string,
    patches: readonly SetupDataPatch[],
    workDir: string,
  ): Promise<string> {
    if (patches.length === 0) return input;
    await Deno.mkdir(workDir, { recursive: true });

    const pairArgs: string[] = [];
    for (const patch of patches) {
      const map = join(workDir, `${patch.form}-map.json`);
      await runUefiModTools(this.context.repoRoot, [
        'uefi',
        'setup-data',
        'map-ifr',
        '--input',
        input,
        '--ifr',
        patch.ifr,
        '--output',
        map,
      ]);
      pairArgs.push('--map', map, '--patch', patch.patch);
    }

    const output = join(workDir, 'setup-data.patched.bin');
    await runUefiModTools(this.context.repoRoot, [
      'uefi',
      'setup-data',
      'apply-patch',
      '--input',
      input,
      ...pairArgs,
      '--output',
      output,
    ]);
    return output;
  }
}
