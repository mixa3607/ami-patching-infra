import { join } from 'node:path';
import type { Stage } from '../pipeline.ts';
import { requireFile } from '../tools/command.ts';
import type { BuildContext } from '../types.ts';

export class PrepareStage implements Stage {
  readonly name = 'prepare';
  readonly dependencies = [] as const;

  async run(context: BuildContext): Promise<string> {
    const output = join(context.buildDir, '00-prepare.rom');
    await requireFile(context.inputRom, 'base ROM');
    if (context.inputRom.startsWith(`${context.buildDir}/`)) {
      throw new Error('--input must be outside --build-dir because prepare clears its workspace');
    }

    console.log(`Preparing ${context.inputRom} -> ${output}`);
    await Deno.remove(context.buildDir, { recursive: true }).catch((error: unknown) => {
      if (!(error instanceof Deno.errors.NotFound)) throw error;
    });
    await Deno.mkdir(join(context.buildDir, 'work'), { recursive: true });
    await Deno.copyFile(context.inputRom, output);
    return output;
  }
}
