import { dirname } from '@std/path';
import { requireFile, runUefiModTools } from '@imb760/lib';
import { z } from 'zod';
import type { BuildContext } from '../types.ts';

const operationSchema = z.object({ apply: z.boolean() }).passthrough();
const patchSchema = z.object({
  version: z.number().int(),
  type: z.literal('AMI-IFR-SCT-Patch'),
  suppressIfPatches: z.array(operationSchema).default([]),
  defaultValuePatches: z.array(operationSchema).default([]),
  oneOfOptionDefaultPatches: z.array(operationSchema).default([]),
}).passthrough();

export class SctTool {
  constructor(private readonly context: BuildContext) {}

  async hasChanges(patch: string): Promise<boolean> {
    await requireFile(patch, 'SCT patch');
    const document = patchSchema.parse(JSON.parse(await Deno.readTextFile(patch)));
    return [
      ...document.suppressIfPatches,
      ...document.defaultValuePatches,
      ...document.oneOfOptionDefaultPatches,
    ].some((operation) => operation.apply);
  }

  async applyPatch(input: string, ifr: string, patch: string, output: string): Promise<void> {
    await Deno.mkdir(dirname(output), { recursive: true });
    await runUefiModTools(this.context.repoRoot, [
      'uefi',
      'sct',
      'apply-patch',
      '--input',
      input,
      '--ifr',
      ifr,
      '--patch',
      patch,
      '--output',
      output,
    ]);
  }
}
