import { join } from '@std/path';
import type { Stage } from '@imb760/lib';
import { renderFirmwareInfo } from '../profile.ts';
import type { MegaracBuildContext } from '../types.ts';

export class FirmwareInfoStage implements Stage<MegaracBuildContext, void> {
  readonly name = 'firmware-info';
  readonly dependencies = ['split'] as const;

  async run(context: MegaracBuildContext): Promise<void> {
    const workDir = join(context.workDir, 'firmware-info');
    await Deno.mkdir(workDir, { recursive: true });

    const input = join(context.workDir, 'partitions/baseline', context.profile.firmwareInfo.partition);
    const baselineBytes = await Deno.readFile(input);
    if (baselineBytes.length !== context.profile.firmwareInfo.expectedSize) {
      throw new Error(
        `Unexpected baseline firmware-info size: expected ${context.profile.firmwareInfo.expectedSize}, got ${baselineBytes.length}`,
      );
    }

    const rendered = renderFirmwareInfo(context.profile.firmwareInfo, context.releaseDigits);
    const output = join(workDir, context.profile.firmwareInfo.partition);
    await Deno.writeFile(output, rendered);
    context.outputs.firmwareInfo = output;
  }
}
