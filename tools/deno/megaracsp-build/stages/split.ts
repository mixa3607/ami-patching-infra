import { join } from '@std/path';
import { requireFile, runUefiModTools, sha256File, type Stage } from '@imb760/lib';
import type { MegaracBuildContext } from '../types.ts';

export class SplitStage implements Stage<MegaracBuildContext, void> {
  readonly name = 'split';
  readonly dependencies = [] as const;

  async run(context: MegaracBuildContext): Promise<void> {
    await requireFile(context.baselinePath, 'baseline BMC image');
    await requireFile(context.partitionsTablePath, 'partitions table');

    const stat = await Deno.stat(context.baselinePath);
    if (stat.size !== context.profile.baseline.size) {
      throw new Error(
        `Baseline size mismatch: expected ${context.profile.baseline.size}, got ${stat.size}`,
      );
    }
    const sha = await sha256File(context.baselinePath);
    if (sha !== context.profile.baseline.sha256) {
      throw new Error(
        `Baseline SHA-256 mismatch: expected ${context.profile.baseline.sha256}, got ${sha}`,
      );
    }

    const outDir = join(context.workDir, 'partitions/baseline');
    await Deno.remove(outDir, { recursive: true }).catch((e) => {
      if (!(e instanceof Deno.errors.NotFound)) throw e;
    });
    await Deno.mkdir(outDir, { recursive: true });

    await runUefiModTools(context.repoRoot, [
      'bin',
      'split',
      '--input',
      context.baselinePath,
      '--table',
      context.partitionsTablePath,
      '--output',
      outDir,
    ]);
  }
}
