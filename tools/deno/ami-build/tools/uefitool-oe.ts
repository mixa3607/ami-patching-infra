import { stringify } from '@std/yaml';
import { basename, dirname, join, resolve } from 'node:path';
import type { BuildContext } from '../types.ts';
import { requireFile, run } from './command.ts';
import type { UefiPath } from './uefi-path.ts';

export interface FirmwareReplacement {
  input: string;
  name: string;
  path: UefiPath;
}

export class UefiToolOe {
  #tool: string;

  constructor(private readonly context: BuildContext) {
    this.#tool = join(context.repoRoot, 'tools/uefitool-oe-cli/install/uefitool-oe-cli');
  }

  async replaceBody(
    rom: string,
    path: UefiPath,
    replacement: string,
  ): Promise<void> {
    await this.replaceBodies(rom, [{ name: basename(replacement), path, input: replacement }]);
  }

  async replaceBodies(rom: string, replacements: readonly FirmwareReplacement[]): Promise<void> {
    await this.#replace(rom, replacements, 'body');
  }

  async replaceSection(
    rom: string,
    path: UefiPath,
    replacement: string,
  ): Promise<void> {
    await this.replaceSections(rom, [{ name: basename(replacement), path, input: replacement }]);
  }

  async replaceSections(rom: string, replacements: readonly FirmwareReplacement[]): Promise<void> {
    await this.#replace(rom, replacements, 'section');
  }

  async #replace(
    rom: string,
    replacements: readonly FirmwareReplacement[],
    inputMode: 'body' | 'section',
  ): Promise<void> {
    if (replacements.length === 0) throw new Error('UEFI replacement list must not be empty');
    await requireFile(this.#tool, 'uefitool-oe-cli');
    const token = crypto.randomUUID();
    const manifest = join(
      this.context.buildDir,
      'work/uefi-oe',
      `${basename(rom)}-${token}.yaml`,
    );
    const temporaryOutput = join(dirname(rom), `.${basename(rom)}.${token}.tmp`);
    const args = ['apply', rom, manifest, temporaryOutput];

    for (const replacement of replacements) {
      await requireFile(replacement.input, `UEFI replacement input '${replacement.name}'`);
    }
    await Deno.mkdir(dirname(manifest), { recursive: true });
    await Deno.writeTextFile(
      manifest,
      stringify({
        schema_version: 1,
        operations: replacements.map((replacement) => ({
          name: replacement.name,
          action: 'replace',
          path: replacement.path,
          input: resolve(replacement.input),
          inputMode,
        })),
      }),
    );

    try {
      await run(this.#tool, args);
      await Deno.rename(temporaryOutput, rom);
    } finally {
      await Deno.remove(temporaryOutput).catch((error: unknown) => {
        if (!(error instanceof Deno.errors.NotFound)) throw error;
      });
    }
  }
}
