#!/usr/bin/env -S deno run --allow-read --allow-write --allow-run --allow-env=REPO_GIT_REF

import { parseArgs } from '@std/cli/parse-args';
import { dirname, fromFileUrl, resolve } from '@std/path';
import { buildPlan, gitVersion, sha256File, type Stage } from '@imb760/lib';
import { loadProfile } from './profile.ts';
import { BridgeStage } from './stages/bridge.ts';
import { DmiStage } from './stages/dmi.ts';
import { ExportBinStage } from './stages/export-bin.ts';
import { ExportIsoStage } from './stages/export-iso.ts';
import { LogosStage } from './stages/logos.ts';
import { McodesStage } from './stages/mcodes.ts';
import { NvarDefaultsStage } from './stages/nvar-defaults.ts';
import { NvramEraseStage } from './stages/nvram-erase.ts';
import { PrepareStage } from './stages/prepare.ts';
import { RollbackStage } from './stages/rollback.ts';
import { SctStage } from './stages/sct.ts';
import { SetupDataStage } from './stages/setup-data.ts';
import { VerifyStage } from './stages/verify.ts';
import type { BuildContext } from './types.ts';

const repoRoot = resolve(dirname(fromFileUrl(import.meta.url)), '../../..');
const amiDir = resolve(repoRoot, 'firmware/ami-bios');

const stages: readonly Stage<BuildContext>[] = [
  new PrepareStage(),
  new DmiStage(),
  new LogosStage(),
  new NvarDefaultsStage(),
  new SetupDataStage(),
  new SctStage(),
  new NvramEraseStage(),
  new McodesStage(),
  new BridgeStage(),
  new RollbackStage(),
  new VerifyStage(),
  new ExportBinStage(),
  new ExportIsoStage(),
];

function usage(): string {
  return `Usage: deno task --cwd tools/deno ami:build [options]

Stages: ${stages.map((stage) => stage.name).join(', ')}

Options:
  --stages <names>      Comma-separated stages (default: export-iso)
  --input <path>        Base ROM (default: profile baseRom relative to repo root)
  --profile <path>      Board profile (default: firmware/ami-bios/profile.yaml)
  --version <value>     Artifact version (default: git tag or short SHA)
  --build-dir <path>    Output directory (default: firmware/ami-bios/build/<version>)
  --help                Show this help`;
}

async function main(): Promise<void> {
  const args = parseArgs(Deno.args, {
    string: ['build-dir', 'input', 'profile', 'stages', 'version'],
    boolean: ['help'],
    default: { stages: 'export-iso', help: false },
    unknown(arg: string) {
      throw new Error(`Unknown argument: ${arg}`);
    },
  });
  if (args.help) {
    console.log(usage());
    return;
  }

  const profilePath = resolve(args.profile ?? resolve(amiDir, 'profile.yaml'));
  const profile = await loadProfile(profilePath);
  const version = args.version ?? await gitVersion(repoRoot);
  const buildDir = resolve(args['build-dir'] ?? resolve(amiDir, 'build', version));
  const boardDir = resolve(amiDir, profile.boardRoot);
  const inputRom = resolve(args.input ?? resolve(repoRoot, profile.baseRom));
  const requested = args.stages.split(',').filter(Boolean);
  const plan = buildPlan(stages, requested);
  const context: BuildContext = {
    amiDir,
    boardDir,
    buildDir,
    completed: [],
    currentRom: undefined,
    inputRom,
    profile,
    repoRoot,
    version,
  };

  console.log(`Plan: ${plan.map((stage) => stage.name).join(' -> ')}`);
  for (const stage of plan) {
    const completedCount = context.completed.length;
    context.currentRom = await stage.run(context);
    if (stage.name !== 'verify' && context.completed.length === completedCount) {
      context.completed.push({
        name: stage.name,
        rom: context.currentRom,
        sha256: await sha256File(context.currentRom),
      });
    }
  }
  console.log(`Last stage output: ${context.currentRom}`);
}

if (import.meta.main) {
  main().catch((error: unknown) => {
    console.error(`build failed: ${error instanceof Error ? error.message : String(error)}`);
    Deno.exit(1);
  });
}
