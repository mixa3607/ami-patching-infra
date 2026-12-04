import { join } from '@std/path';
import { runUefiModTools, type Stage } from '@imb760/lib';
import type { MegaracBuildContext } from '../types.ts';

export class CombineStage implements Stage<MegaracBuildContext, void> {
  readonly name = 'combine';
  readonly dependencies = [
    'uboot-env',
    'firmware-info',
    'config-jffs2',
    'payload-slot',
    'root-cramfs',
  ] as const;

  async run(context: MegaracBuildContext): Promise<void> {
    const baselineDir = join(context.workDir, 'partitions/baseline');
    const stagedDir = join(context.workDir, 'partitions/staged');
    await Deno.remove(stagedDir, { recursive: true }).catch((e) => {
      if (!(e instanceof Deno.errors.NotFound)) throw e;
    });
    await Deno.mkdir(stagedDir, { recursive: true });

    for await (const entry of Deno.readDir(baselineDir)) {
      if (entry.isFile) {
        await Deno.copyFile(join(baselineDir, entry.name), join(stagedDir, entry.name));
      }
    }

    if (
      !context.outputs.ubootEnv || !context.outputs.firmwareInfo || !context.outputs.configPartitions ||
      !context.outputs.payloadSlot || !context.outputs.rootFs
    ) {
      throw new Error('combine requires all partition stages to complete');
    }

    await Deno.copyFile(context.outputs.ubootEnv, join(stagedDir, context.profile.ubootEnv.partition));
    await Deno.copyFile(context.outputs.firmwareInfo, join(stagedDir, context.profile.firmwareInfo.partition));
    for (const [name, file] of context.outputs.configPartitions) {
      await Deno.copyFile(file, join(stagedDir, name));
    }
    await Deno.copyFile(context.outputs.rootFs, join(stagedDir, context.profile.rootFs.partition));
    await Deno.copyFile(context.outputs.payloadSlot, join(stagedDir, context.profile.payloadSlot.partition));

    const outputFileName = context.profile.outputName
      .replaceAll('{ver}', context.releaseDigits)
      .replaceAll('{version}', context.version);
    const outputPath = join(context.buildDir, outputFileName);
    await Deno.remove(outputPath).catch((e) => {
      if (!(e instanceof Deno.errors.NotFound)) throw e;
    });

    await runUefiModTools(context.repoRoot, [
      'bin',
      'combine',
      '--input',
      context.baselinePath,
      '--table',
      context.partitionsTablePath,
      '--partitions',
      stagedDir,
      '--output',
      outputPath,
    ]);

    context.outputs.finalImage = outputPath;
  }
}
