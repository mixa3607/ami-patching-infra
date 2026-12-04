import { join } from '@std/path';
import type { Stage } from '@imb760/lib';
import { ArtifactPublisher } from '../tools/artifacts.ts';
import type { BuildContext } from '../types.ts';

export class ExportBinStage implements Stage<BuildContext> {
  readonly name = 'export-bin';
  readonly dependencies = ['verify'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('export-bin requires a completed ROM build');

    const output = join(
      context.buildDir,
      context.profile.exportBin.romName.replaceAll('{version}', context.version),
    );
    console.log(`Exporting ${context.currentRom} -> ${output}`);
    return await new ArtifactPublisher(context).exportRom(context.currentRom, output);
  }
}
