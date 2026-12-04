import { join } from 'node:path';
import type { BuildContext } from '../types.ts';
import { requireFile, run } from './command.ts';

export abstract class UefiModTool {
  readonly #executable: string;

  protected constructor(context: BuildContext) {
    this.#executable = join(context.repoRoot, 'vendor/uefi-mod-tools/install/uefi-mod-tools');
  }

  protected async invoke(args: string[]): Promise<void> {
    await requireFile(this.#executable, 'uefi-mod-tools');
    await run(this.#executable, args);
  }
}
