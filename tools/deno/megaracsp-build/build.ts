#!/usr/bin/env -S deno run --allow-read --allow-write --allow-run --allow-env=REPO_GIT_REF,SOURCE_DATE_EPOCH

import { parseArgs } from '@std/cli/parse-args';
import { dirname, fromFileUrl, join, resolve } from '@std/path';
import { buildPlan, gitVersion, type Stage } from '@imb760/lib';
import { loadMegaracProfile, parseMacFromText, parseReleaseDigits } from './profile.ts';
import { CombineStage } from './stages/combine.ts';
import { ConfigJffs2Stage } from './stages/config-jffs2.ts';
import { FirmwareInfoStage } from './stages/firmware-info.ts';
import { PayloadSlotStage } from './stages/payload-slot.ts';
import { RootCramfsStage } from './stages/root-cramfs.ts';
import { SplitStage } from './stages/split.ts';
import { UbootEnvStage } from './stages/uboot-env.ts';
import { VerifyStage } from './stages/verify.ts';
import type { MegaracBuildContext } from './types.ts';

const repoRoot = resolve(dirname(fromFileUrl(import.meta.url)), '../../..');
const defaultFirmwareDir = resolve(repoRoot, 'firmware/megaracsp-bmc');

const stages: readonly Stage<MegaracBuildContext, void>[] = [
  new SplitStage(),
  new UbootEnvStage(),
  new FirmwareInfoStage(),
  new ConfigJffs2Stage(),
  new PayloadSlotStage(),
  new RootCramfsStage(),
  new CombineStage(),
  new VerifyStage(),
];

function usage(): string {
  return `Usage: deno task --cwd tools/deno megaracsp:build [options]

Stages: ${stages.map((stage) => stage.name).join(', ')}

Options:
  --stages <names>        Comma-separated stages (default: verify)
  --profile <path>        Profile YAML (default: firmware/megaracsp-bmc/profile.yaml)
  --payloads-dir <path>   Directory containing staged payload folders (required for payload-slot)
  --payload-loop <path>   Compiled ARM payload-loop binary (required for root-cramfs)
  --version <value>       Artifact version suffix (default: REPO_GIT_REF or git tag/sha)
  --build-dir <path>      Output directory (default: firmware/megaracsp-bmc/build/<version>)
  --help                  Show this help`;
}

async function resolveMac(firmwareDir: string, macFile: string, fallbackFile: string): Promise<string> {
  const primary = resolve(firmwareDir, macFile);
  try {
    const stat = await Deno.stat(primary);
    if (stat.isFile) {
      return parseMacFromText(await Deno.readTextFile(primary), primary);
    }
  } catch (error) {
    if (!(error instanceof Deno.errors.NotFound)) throw error;
  }
  const fallback = resolve(firmwareDir, fallbackFile);
  console.warn(`WARNING: ${macFile} not found, falling back to ${fallbackFile}`);
  return parseMacFromText(await Deno.readTextFile(fallback), fallback);
}

async function main(): Promise<void> {
  const args = parseArgs(Deno.args, {
    string: ['build-dir', 'payload-loop', 'payloads-dir', 'profile', 'stages', 'version'],
    boolean: ['help'],
    default: { stages: 'verify', help: false },
    unknown(arg: string) {
      throw new Error(`Unknown argument: ${arg}`);
    },
  });
  if (args.help) {
    console.log(usage());
    return;
  }

  const profilePath = resolve(args.profile ?? resolve(defaultFirmwareDir, 'profile.yaml'));
  const firmwareDir = dirname(profilePath);
  const profile = await loadMegaracProfile(profilePath);
  const version = args.version ?? await gitVersion(repoRoot);
  const releaseDigits = parseReleaseDigits(
    await Deno.readTextFile(resolve(firmwareDir, profile.versionFile)),
  );
  const mac = await resolveMac(firmwareDir, profile.macFile, profile.macFallbackFile);
  const buildDir = resolve(args['build-dir'] ?? resolve(firmwareDir, 'build', version));
  const workDir = join(buildDir, 'work');
  const payloadsDir = resolve(args['payloads-dir'] ?? join(firmwareDir, 'work/payloads'));
  const payloadLoopBinary = resolve(args['payload-loop'] ?? '/tmp/payload-loop');

  const context: MegaracBuildContext = {
    repoRoot,
    firmwareDir,
    buildDir,
    workDir,
    baselinePath: resolve(repoRoot, profile.baseline.path),
    partitionsTablePath: resolve(firmwareDir, profile.partitionsTable),
    payloadsDir,
    payloadLoopBinary,
    version,
    releaseDigits,
    mac,
    profile,
    outputs: {},
  };

  const requested = args.stages.split(',').filter(Boolean);
  const plan = buildPlan(stages, requested);

  await Deno.mkdir(workDir, { recursive: true });
  console.log(`Plan: ${plan.map((stage) => stage.name).join(' -> ')}`);
  console.log(`Release: ${releaseDigits}, Version: ${version}, MAC: ${mac}`);
  for (const stage of plan) {
    await stage.run(context);
  }
  if (context.outputs.finalImage) {
    console.log(`Final BMC image: ${context.outputs.finalImage}`);
  }
}

if (import.meta.main) {
  main().catch((error: unknown) => {
    console.error(`build failed: ${error instanceof Error ? error.message : String(error)}`);
    Deno.exit(1);
  });
}
