import { join } from '@std/path';
import { sha256File } from '@imb760/lib';
import type { BuildContext } from '../types.ts';

export class ArtifactPublisher {
  constructor(private readonly context: BuildContext) {}

  async exportRom(input: string, output: string): Promise<string> {
    await Deno.copyFile(input, output);
    await this.record('export-bin', output);
    return output;
  }

  async record(name: string, artifact: string): Promise<void> {
    this.context.completed.push({ name, rom: artifact, sha256: await sha256File(artifact) });
    await this.#writeManifest();
  }

  async #writeManifest(): Promise<void> {
    const finalRom = this.context.completed.find((stage) => stage.name === 'export-bin');
    if (!finalRom) throw new Error('Cannot write artifact manifest before export-bin');
    const manifest = {
      version: this.context.version,
      input: this.context.inputRom,
      stages: this.context.completed,
      final_rom: finalRom.rom,
      final_sha256: finalRom.sha256,
    };
    await Deno.writeTextFile(
      join(this.context.buildDir, 'manifest.json'),
      `${JSON.stringify(manifest, null, 2)}\n`,
    );
  }
}
