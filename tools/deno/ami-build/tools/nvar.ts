import { basename, join } from '@std/path';
import { requireFile, runUefiModTools } from '@imb760/lib';
import { z } from 'zod';
import type { BuildContext } from '../types.ts';

const patchSchema = z.object({
  version: z.number().int(),
  type: z.literal('BiosDefaults-Store-Patch'),
  varPatches: z.array(z.unknown()),
}).passthrough();

export interface NvarPatch {
  form: string;
  ifr: string;
  patch: string;
}

export class NvarTool {
  constructor(private readonly context: BuildContext) {}

  async hasChanges(patch: string): Promise<boolean> {
    await requireFile(patch, 'NVAR patch');
    const document = patchSchema.parse(JSON.parse(await Deno.readTextFile(patch)));
    return document.varPatches.length > 0;
  }

  async applyPatches(
    input: string,
    patches: readonly NvarPatch[],
    workDir: string,
  ): Promise<string> {
    if (patches.length === 0) return input;
    await Deno.mkdir(workDir, { recursive: true });

    const pairArgs: string[] = [];
    for (const patch of patches) {
      const storeMap = join(workDir, `${patch.form}-store-map.json`);
      await runUefiModTools(this.context.repoRoot, [
        'uefi',
        'nvar',
        'map',
        '--input',
        input,
        '--ifr',
        patch.ifr,
        '--output',
        storeMap,
      ]);
      pairArgs.push('--map', storeMap, '--patch', patch.patch);
    }

    const output = join(workDir, `patched-${basename(input)}`);
    await runUefiModTools(this.context.repoRoot, [
      'uefi',
      'nvar',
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
