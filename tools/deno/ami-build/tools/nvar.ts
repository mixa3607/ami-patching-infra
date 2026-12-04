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

    const nvarMap = join(workDir, 'nvar-map.json');
    await runUefiModTools(this.context.repoRoot, ['uefi', 'nvar', 'map', '--input', input, '--output', nvarMap]);

    let current = input;
    for (const [index, patch] of patches.entries()) {
      const storeMap = join(workDir, `${patch.form}-store-map.json`);
      const output = join(workDir, `${index + 1}-${basename(input)}`);
      await runUefiModTools(this.context.repoRoot, [
        'uefi',
        'nvar',
        'map-ifr-stores',
        '--input',
        nvarMap,
        '--ifr',
        patch.ifr,
        '--output',
        storeMap,
      ]);
      await runUefiModTools(this.context.repoRoot, [
        'uefi',
        'nvar',
        'apply-patch',
        '--input',
        current,
        '--map',
        storeMap,
        '--patch',
        patch.patch,
        '--output',
        output,
        ...(index === 0 ? [] : ['--ignore-checksums']),
      ]);
      current = output;
    }
    return current;
  }
}
