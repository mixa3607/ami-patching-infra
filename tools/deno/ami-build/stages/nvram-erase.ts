import { join } from '@std/path';
import type { Stage } from '@imb760/lib';
import { NvramEraser } from '../tools/nvram-eraser.ts';
import type { BuildContext } from '../types.ts';

export class NvramEraseStage implements Stage<BuildContext> {
  readonly name = 'nvram-erase';
  readonly dependencies = ['sct'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('nvram-erase requires an SCT-patched ROM');

    const output = join(context.buildDir, '60-nvram-erase.rom');
    console.log(`Erasing NVRAM ranges in ${context.currentRom} -> ${output}`);
    await new NvramEraser(context).eraseEntries(
      context.currentRom,
      output,
      context.profile.nvramErase.entryIds,
    );
    return output;
  }
}
