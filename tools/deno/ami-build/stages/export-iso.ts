import type { Stage } from '../pipeline.ts';
import { IsoExporter } from '../tools/iso-exporter.ts';
import type { BuildContext } from '../types.ts';

export class ExportIsoStage implements Stage {
  readonly name = 'export-iso';
  readonly dependencies = ['export-bin'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('export-iso requires the final BIN from export-bin');

    const exporter = new IsoExporter(context);
    const output = exporter.outputPath();
    console.log(`Exporting ${context.currentRom} -> ${output}`);
    return await exporter.export(context.currentRom);
  }
}
