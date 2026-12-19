#!/usr/bin/env -S deno run --allow-read --allow-write --allow-run

import { dirname, fromFileUrl, join, resolve } from '@std/path';
import { stringify } from '@std/yaml';
import { UefiToolNe } from '../../tools/deno/ami-build/tools/uefitool-ne.ts';

const scriptDir = dirname(fromFileUrl(import.meta.url));
const repoRoot = resolve(scriptDir, '../..');
const baseRom = resolve(
  repoRoot,
  'firmware/ami-bios/build/s0-mc0/IMB760_BIOS_AMI_mixa3607_mod-s0-mc0.rom',
);
const ifrJson = resolve(
  repoRoot,
  'firmware/ami-bios/build/s0-mc0/work/nvar-defaults/extracted/forms/SocketSetup.sct.0.0.uefi.ifr.json',
);
const outDir = resolve(repoRoot, 'firmware/ami-bios/build/s0-clean');
const workDir = join(outDir, 'work');
const outRom = join(outDir, 'IMB760_BIOS_AMI_mixa3607_mod-s0-clean.rom');

const uefiOeTool = join(repoRoot, 'tools/uefitool-oe-cli/install/uefitool-oe-cli');
const uefiModTools = join(repoRoot, 'vendor/uefi-mod-tools/install/uefi-mod-tools');

const nvarPatch = join(scriptDir, 'patches/BiosDefaults-s0.json');
const setupDataPatch = join(scriptDir, 'patches/SetupData-s0.json');

const pathAf51 = [
  { kind: 'region', subtype: 'bios' },
  { kind: 'volume', fsGuid: '61C0F511-A691-4F54-974F-B9A42172CE53' },
  { kind: 'file', guid: 'AF516361-B4C5-436E-A7E3-A149A31B1461', subtype: 'freeform' },
  { kind: 'section', subtype: 'raw' },
];
const path9221 = [
  { kind: 'region', subtype: 'bios' },
  { kind: 'volume', fsGuid: '4F1C52D3-D824-4D2A-A2F0-EC40C23C5916' },
  { kind: 'file', guid: '9E21FD93-9C72-4C15-8C4B-E77F1DB2D792', subtype: 'volume image' },
  { kind: 'section', subtype: 'guid defined', index: 0 },
  { kind: 'volume', fsGuid: '5C60F367-A505-419A-859E-2A4FF6CA6FE5' },
  { kind: 'file', guid: '9221315B-30BB-46B5-813E-1B1BF4712BD3', subtype: 'freeform' },
  { kind: 'section', subtype: 'guid defined', index: 0 },
  { kind: 'section', subtype: 'raw' },
];
const pathSetupData = [
  { kind: 'region', subtype: 'bios' },
  { kind: 'volume', fsGuid: '5C60F367-A505-419A-859E-2A4FF6CA6FE5' },
  { kind: 'file', guid: 'FE612B72-203C-47B1-8560-A66D946EB371', subtype: 'freeform' },
  { kind: 'section', subtype: 'freeform subtype guid' },
];

async function runCmd(cmd: string, args: string[]): Promise<void> {
  const proc = new Deno.Command(cmd, { args, stdout: 'inherit', stderr: 'inherit' });
  const res = await proc.output();
  if (!res.success) {
    throw new Error(`Command failed (${res.code}): ${cmd} ${args.join(' ')}`);
  }
}

await Deno.mkdir(workDir, { recursive: true });

// deno-lint-ignore no-explicit-any
const reader = new UefiToolNe({ repoRoot, buildDir: outDir } as any);

const af51In = join(workDir, 'AF516361.bin');
const n9221In = join(workDir, '9221315B.bin');
const sdIn = join(workDir, 'SetupData.bin');

await reader.extract(baseRom, workDir, [
  { path: pathAf51, output: af51In, mode: 'body' },
  { path: path9221, output: n9221In, mode: 'body' },
  { path: pathSetupData, output: sdIn, mode: 'body' },
]);

const af51Map = join(workDir, 'AF516361.map.json');
const af51Out = join(workDir, 'AF516361.patched.bin');
await runCmd(uefiModTools, ['uefi', 'nvar', 'map', '--input', af51In, '--ifr', ifrJson, '--output', af51Map]);
await runCmd(uefiModTools, ['uefi', 'nvar', 'apply-patch', '--input', af51In, '--map', af51Map, '--patch', nvarPatch, '--output', af51Out]);

const n9221Map = join(workDir, '9221315B.map.json');
const n9221Out = join(workDir, '9221315B.patched.bin');
await runCmd(uefiModTools, ['uefi', 'nvar', 'map', '--input', n9221In, '--ifr', ifrJson, '--output', n9221Map]);
await runCmd(uefiModTools, ['uefi', 'nvar', 'apply-patch', '--input', n9221In, '--map', n9221Map, '--patch', nvarPatch, '--output', n9221Out]);

const sdMap = join(workDir, 'SetupData.map.json');
const sdOut = join(workDir, 'SetupData.patched.bin');
await runCmd(uefiModTools, ['uefi', 'setup-data', 'map-ifr', '--input', sdIn, '--ifr', ifrJson, '--output', sdMap]);
await runCmd(uefiModTools, ['uefi', 'setup-data', 'apply-patch', '--input', sdIn, '--map', sdMap, '--patch', setupDataPatch, '--output', sdOut]);

const manifestPath = join(workDir, 's0-clean.yaml');
await Deno.writeTextFile(
  manifestPath,
  stringify({
    schema_version: 1,
    operations: [
      { name: 'AF516361-BiosDefaults', action: 'replace', path: pathAf51, input: af51Out, inputMode: 'body' },
      { name: '9221315B-BiosDefaults', action: 'replace', path: path9221, input: n9221Out, inputMode: 'body' },
      { name: 'SetupData', action: 'replace', path: pathSetupData, input: sdOut, inputMode: 'body' },
    ],
  }),
);

await Deno.remove(outRom).catch(() => {});
await runCmd(uefiOeTool, ['apply', baseRom, manifestPath, outRom]);

// Verify invariants: 32 MiB size, IFD, hardware FIT pointer, UEFI tree
const romBytes = await Deno.readFile(outRom);
if (romBytes.length !== 32 * 1024 * 1024) throw new Error(`Unexpected size: ${romBytes.length}`);
const dv = new DataView(romBytes.buffer, romBytes.byteOffset, romBytes.byteLength);
if (dv.getUint32(0x10, true) !== 0x0ff0a55a) throw new Error('Bad IFD signature');
const fitPtr = dv.getUint32(0x01ffffc0, true);
const fitOff = (fitPtr - 0xfe000000) >>> 0;
const fitSig = new TextDecoder().decode(romBytes.subarray(fitOff, fitOff + 8));
if (fitSig !== '_FIT_   ') throw new Error(`Bad FIT sig at 0x${fitOff.toString(16)}: ${fitSig}`);

// Verify patched AF516361 byte (SocketProcessorCoreConfig:0xf9 @ NVAR 0x2c9b) == 0x00 in outRom!
const verifyAf51 = join(workDir, 'verify-AF516361.bin');
await reader.extract(outRom, workDir, [{ path: pathAf51, output: verifyAf51, mode: 'body' }]);
const af51Bytes = await Deno.readFile(verifyAf51);
if (af51Bytes[0x2c9b] !== 0x00) {
  throw new Error(`Expected AF516361[0x2c9b] == 0x00, got 0x${af51Bytes[0x2c9b].toString(16)}`);
}
console.log(`VERIFIED clean s0 ROM (NO C-HOOK): ${outRom} (FIT @ 0x${fitOff.toString(16)}, AF516361[0x2c9b]=0x00 OK)`);
