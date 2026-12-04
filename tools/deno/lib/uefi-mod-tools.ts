import { join } from '@std/path';
import { requireFile, run } from './command.ts';

export async function runUefiModTools(repoRoot: string, args: readonly string[]): Promise<void> {
  const executable = join(repoRoot, 'vendor/uefi-mod-tools/install/uefi-mod-tools');
  await requireFile(executable, 'uefi-mod-tools');
  await run(executable, args);
}
