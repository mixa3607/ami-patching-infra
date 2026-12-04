import { dirname } from 'node:path';
import { z } from 'zod';
import type { BuildContext } from '../types.ts';
import { requireFile } from './command.ts';
import { UefiModTool } from './uefi-mod-tools.ts';

const operationSchema = z.object({ apply: z.boolean() }).passthrough();
const patchSchema = z.object({
  version: z.number().int(),
  type: z.literal('AMI-IFR-SCT-Patch'),
  suppressIfPatches: z.array(operationSchema).default([]),
  defaultValuePatches: z.array(operationSchema).default([]),
  oneOfOptionDefaultPatches: z.array(operationSchema).default([]),
}).passthrough();

export class SctTool extends UefiModTool {
  constructor(context: BuildContext) {
    super(context);
  }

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
    await this.invoke([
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
