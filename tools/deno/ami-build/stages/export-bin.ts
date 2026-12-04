import { join } from 'node:path';
import type { Stage } from '../pipeline.ts';
import { ArtifactPublisher } from '../tools/artifacts.ts';
import type { BuildContext } from '../types.ts';

export class ExportBinStage implements Stage {
  readonly name = 'export-bin';
  readonly dependencies = ['bridge'] as const;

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
