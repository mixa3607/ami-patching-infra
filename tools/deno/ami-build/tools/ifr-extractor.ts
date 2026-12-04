import { join } from 'node:path';
import type { BuildContext } from '../types.ts';
import { requireFile, run } from './command.ts';

export class IfrExtractor {
  readonly #executable: string;

  constructor(context: BuildContext) {
    this.#executable = join(
      context.repoRoot,
      'vendor/ifrextractor/install/ifrextractor',
    );
  }

  async extractJson(section: string): Promise<string> {
    await requireFile(this.#executable, 'IFR extractor');
    await run(this.#executable, [section, 'json']);

    const output = `${section}.0.0.uefi.ifr.json`;
    await requireFile(output, 'IFR JSON');
    return output;
  }
}
