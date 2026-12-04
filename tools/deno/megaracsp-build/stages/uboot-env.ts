import { join } from '@std/path';
import { runUefiModTools, type Stage } from '@imb760/lib';
import { z } from 'zod';
import type { MegaracBuildContext } from '../types.ts';

const ubootEnvSchema = z.object({
  variables: z.record(z.string(), z.string()),
}).passthrough();

export class UbootEnvStage implements Stage<MegaracBuildContext, void> {
  readonly name = 'uboot-env';
  readonly dependencies = ['split'] as const;

  async run(context: MegaracBuildContext): Promise<void> {
    const workDir = join(context.workDir, 'uboot-env');
    await Deno.mkdir(workDir, { recursive: true });

    const input = join(context.workDir, 'partitions/baseline', context.profile.ubootEnv.partition);
    const readJson = join(workDir, 'env-in.json');
    const patchedJson = join(workDir, 'env-patched.json');
    const output = join(workDir, context.profile.ubootEnv.partition);
    const verifiedJson = join(workDir, 'env-verified.json');

    await runUefiModTools(context.repoRoot, ['uboot', 'env-read', '--input', input, '--output', readJson]);
    const env = ubootEnvSchema.parse(JSON.parse(await Deno.readTextFile(readJson)));
    for (const key of context.profile.ubootEnv.macVariables) {
      env.variables[key] = context.mac;
    }
    await Deno.writeTextFile(patchedJson, `${JSON.stringify(env, null, 2)}\n`);

    await runUefiModTools(context.repoRoot, ['uboot', 'env-write', '--input', patchedJson, '--output', output]);
    await runUefiModTools(context.repoRoot, ['uboot', 'env-read', '--input', output, '--output', verifiedJson]);

    const verified = ubootEnvSchema.parse(JSON.parse(await Deno.readTextFile(verifiedJson)));
    for (const key of context.profile.ubootEnv.macVariables) {
      if (verified.variables[key] !== context.mac) {
        throw new Error(`U-Boot env verification failed for ${key}: got ${verified.variables[key]}`);
      }
    }
    context.outputs.ubootEnv = output;
  }
}
