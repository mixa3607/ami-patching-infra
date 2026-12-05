import { join } from '@std/path';
import { z } from 'zod';
import { requireFile, run } from './command.ts';

const ubootEnvSchema = z.object({
  variables: z.record(z.string(), z.string()),
}).passthrough();

export interface UbootEnv {
  variables: Record<string, string>;
  [key: string]: unknown;
}

export async function runUefiModTools(repoRoot: string, args: readonly string[]): Promise<void> {
  const executable = join(repoRoot, 'vendor/uefi-mod-tools/install/uefi-mod-tools');
  await requireFile(executable, 'uefi-mod-tools');
  await run(executable, args);
}

export async function binSplit(
  repoRoot: string,
  options: { input: string; table: string; outputDir: string },
): Promise<void> {
  await runUefiModTools(repoRoot, [
    'bin',
    'split',
    '--input',
    options.input,
    '--table',
    options.table,
    '--output',
    options.outputDir,
  ]);
}

export async function binCombine(
  repoRoot: string,
  options: { input: string; table: string; partitionsDir: string; output: string },
): Promise<void> {
  await runUefiModTools(repoRoot, [
    'bin',
    'combine',
    '--input',
    options.input,
    '--table',
    options.table,
    '--partitions',
    options.partitionsDir,
    '--output',
    options.output,
  ]);
}

export async function ubootEnvRead(
  repoRoot: string,
  input: string,
  jsonOutput: string,
): Promise<UbootEnv> {
  await runUefiModTools(repoRoot, ['uboot', 'env-read', '--input', input, '--output', jsonOutput]);
  return ubootEnvSchema.parse(JSON.parse(await Deno.readTextFile(jsonOutput)));
}

export async function ubootEnvWrite(
  repoRoot: string,
  env: UbootEnv,
  jsonInput: string,
  output: string,
): Promise<void> {
  await Deno.writeTextFile(jsonInput, `${JSON.stringify(env, null, 2)}\n`);
  await runUefiModTools(repoRoot, ['uboot', 'env-write', '--input', jsonInput, '--output', output]);
}
