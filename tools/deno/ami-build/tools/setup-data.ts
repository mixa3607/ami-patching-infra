import { join } from 'node:path';
import { z } from 'zod';
import type { BuildContext } from '../types.ts';
import { requireFile } from './command.ts';
import { UefiModTool } from './uefi-mod-tools.ts';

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

export class SetupDataTool extends UefiModTool {
  constructor(context: BuildContext) {
    super(context);
  }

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

    let current = input;
    for (const [index, patch] of patches.entries()) {
      const map = join(workDir, `${index + 1}-${patch.form}-map.json`);
      const output = join(workDir, `${index + 1}-setup-data.bin`);
      await this.invoke([
        'uefi',
        'setup-data',
        'map-ifr',
        '--input',
        current,
        '--ifr',
        patch.ifr,
        '--output',
        map,
      ]);
      await this.invoke([
        'uefi',
        'setup-data',
        'apply-patch',
        '--input',
        current,
        '--map',
        map,
        '--patch',
        patch.patch,
        '--output',
        output,
      ]);
      current = output;
    }
    return current;
  }
}
