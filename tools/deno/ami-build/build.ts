#!/usr/bin/env -S deno run --allow-read --allow-write --allow-run --allow-env=REPO_GIT_REF

import { parseArgs } from 'node:util';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { buildPlan, type Stage } from './pipeline.ts';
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
import { SctStage } from './stages/sct.ts';
import { SetupDataStage } from './stages/setup-data.ts';
import { sha256 } from './tools/artifacts.ts';
import type { BuildContext } from './types.ts';

const repoRoot = resolve(dirname(fileURLToPath(import.meta.url)), '../../..');
const amiDir = resolve(repoRoot, 'firmware/ami-bios');

const stages: readonly Stage[] = [
  new PrepareStage(),
  new DmiStage(),
  new LogosStage(),
  new NvarDefaultsStage(),
  new SetupDataStage(),
  new SctStage(),
  new NvramEraseStage(),
  new McodesStage(),
  new BridgeStage(),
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

async function gitVersion(): Promise<string> {
  if (Deno.env.get('REPO_GIT_REF')) return Deno.env.get('REPO_GIT_REF')!;

  const tags = await new Deno.Command('git', {
    args: ['tag', '--points-at', 'HEAD'],
    cwd: repoRoot,
    stdout: 'piped',
  }).output();
  const tag = new TextDecoder().decode(tags.stdout).split('\n')[0].replaceAll('+', '');
  if (tag) return tag;

  const commit = await new Deno.Command('git', {
    args: ['rev-parse', '--short', 'HEAD'],
    cwd: repoRoot,
    stdout: 'piped',
  }).output();
  if (!commit.success) throw new Error('Unable to determine the Git version');
  return new TextDecoder().decode(commit.stdout).trim();
}

async function main(): Promise<void> {
  const { values } = parseArgs({
    args: Deno.args,
    options: {
      'build-dir': { type: 'string' },
      help: { type: 'boolean', default: false },
      input: { type: 'string' },
      profile: { type: 'string' },
      stages: { type: 'string', default: 'export-iso' },
      version: { type: 'string' },
    },
    strict: true,
  });
  if (values.help) {
    console.log(usage());
    return;
  }

  const profilePath = resolve(values.profile ?? resolve(amiDir, 'profile.yaml'));
  const profile = await loadProfile(profilePath);
  const version = values.version ?? await gitVersion();
  const buildDir = resolve(values['build-dir'] ?? resolve(amiDir, 'build', version));
  const boardDir = resolve(amiDir, profile.boardRoot);
  const inputRom = resolve(values.input ?? resolve(repoRoot, profile.baseRom));
  const requested = values.stages.split(',').filter(Boolean);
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
    if (context.completed.length === completedCount) {
      context.completed.push({
        name: stage.name,
        rom: context.currentRom,
        sha256: await sha256(context.currentRom),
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
