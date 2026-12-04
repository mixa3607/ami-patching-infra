import { createHash } from 'node:crypto';
import { join } from 'node:path';
import type { BuildContext } from '../types.ts';

export class ArtifactPublisher {
  constructor(private readonly context: BuildContext) {}

  async exportRom(input: string, output: string): Promise<string> {
    await Deno.copyFile(input, output);
    await this.record('export-bin', output);
    return output;
  }

  async record(name: string, artifact: string): Promise<void> {
    this.context.completed.push({ name, rom: artifact, sha256: await sha256(artifact) });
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

export async function sha256(path: string): Promise<string> {
  const hash = createHash('sha256');
  const file = await Deno.open(path, { read: true });
  try {
    const buffer = new Uint8Array(1024 * 1024);
    while (true) {
      const size = await file.read(buffer);
      if (size === null) break;
      hash.update(buffer.subarray(0, size));
    }
  } finally {
    file.close();
  }
  return hash.digest('hex');
}
