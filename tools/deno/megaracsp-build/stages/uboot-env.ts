import { join } from '@std/path';
import { type Stage, ubootEnvRead, ubootEnvWrite } from '@imb760/lib';
import type { MegaracBuildContext } from '../types.ts';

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

    const env = await ubootEnvRead(context.repoRoot, input, readJson);
    for (const key of context.profile.ubootEnv.macVariables) {
      env.variables[key] = context.mac;
    }
    await ubootEnvWrite(context.repoRoot, env, patchedJson, output);

    const verified = await ubootEnvRead(context.repoRoot, output, verifiedJson);
    for (const key of context.profile.ubootEnv.macVariables) {
      if (verified.variables[key] !== context.mac) {
        throw new Error(`U-Boot env verification failed for ${key}: got ${verified.variables[key]}`);
      }
    }
    context.outputs.ubootEnv = output;
  }
}
