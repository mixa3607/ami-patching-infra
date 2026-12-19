#!/usr/bin/env -S deno run --allow-read --allow-write --allow-run

import { dirname, fromFileUrl, join, resolve } from '@std/path';
import { stringify } from '@std/yaml';
import { genfwFixupIa32 } from '../../tools/deno/ami-build/tools/genfw-fixup.ts';

const scriptDir = dirname(fromFileUrl(import.meta.url));
const repoRoot = resolve(scriptDir, '../..');
const baseRom = resolve(
  repoRoot,
  'firmware/ami-bios/build/s0-mc0/IMB760_BIOS_AMI_mixa3607_mod-s0-mc0.rom',
);
const outDir = resolve(repoRoot, 'firmware/ami-bios/build/s0-diag');
const outRom = join(outDir, 'IMB760_BIOS_AMI_mixa3607_mod-s0-diag.rom');
const diagPeiDir = join(scriptDir, 'diag-pei');
const compBuildDir = join(outDir, 'component');
const uefiOeTool = join(repoRoot, 'tools/uefitool-oe-cli/install/uefitool-oe-cli');
const uefiNeTool = join(repoRoot, 'tools/uefitool-ne-cli/install/uefitool-ne-cli');

const TARGET_PEI_PE32_BYTES = 2260;

async function runCmd(cmd: string, args: string[]): Promise<void> {
  const proc = new Deno.Command(cmd, { args, stdout: 'inherit', stderr: 'inherit' });
  const res = await proc.output();
  if (!res.success) {
    throw new Error(`Command failed (${res.code}): ${cmd} ${args.join(' ')}`);
  }
}

await Deno.mkdir(compBuildDir, { recursive: true });
await runCmd('make', ['-C', diagPeiDir, `BUILD_DIR=${compBuildDir}`, 'clean', 'all']);

const rawEfi = await Deno.readFile(join(compBuildDir, 'Stepping0DiagPei.efi'));
let flatEfi = genfwFixupIa32(rawEfi);
console.log(`Stepping0DiagPei: raw=${rawEfi.length}B flat=${flatEfi.length}B budget=${TARGET_PEI_PE32_BYTES}B`);
if (flatEfi.length > TARGET_PEI_PE32_BYTES) {
  throw new Error(`Flat PE32 (${flatEfi.length}B) exceeds ${TARGET_PEI_PE32_BYTES}B budget!`);
}
if (flatEfi.length < TARGET_PEI_PE32_BYTES) {
  const padded = new Uint8Array(TARGET_PEI_PE32_BYTES);
  padded.set(flatEfi, 0);
  flatEfi = padded;
}
const flatPath = join(compBuildDir, 'Stepping0DiagPei.flat.efi');
await Deno.writeFile(flatPath, flatEfi);

const manifestPath = join(outDir, 'inject-diag.yaml');
await Deno.writeTextFile(
  manifestPath,
  stringify({
    schema_version: 1,
    operations: [
      {
        name: 's0-diag-pei-pe32',
        action: 'replace',
        path: [
          { kind: 'region', subtype: 'bios' },
          { kind: 'volume', fsGuid: '61C0F511-A691-4F54-974F-B9A42172CE53' },
          { kind: 'file', guid: '0A602C5B-05A0-40C4-9181-EDCD891D0003', subtype: 'pei module' },
          { kind: 'section', subtype: 'pe32 image' },
        ],
        input: flatPath,
        inputMode: 'body',
      },
    ],
  }),
);

await Deno.remove(outRom).catch(() => {});
await runCmd(uefiOeTool, ['apply', baseRom, manifestPath, outRom]);

// Verify invariants: 32 MiB size, IFD signature, hardware FIT pointer, UEFI tree parse
const romBytes = await Deno.readFile(outRom);
if (romBytes.length !== 32 * 1024 * 1024) {
  throw new Error(`Unexpected ROM size: ${romBytes.length}`);
}
const dv = new DataView(romBytes.buffer, romBytes.byteOffset, romBytes.byteLength);
const ifdSig = dv.getUint32(0x10, true);
if (ifdSig !== 0x0ff0a55a) {
  throw new Error(`Bad IFD signature: 0x${ifdSig.toString(16)}`);
}
const fitPtr = dv.getUint32(0x01ffffc0, true);
const fitOff = (fitPtr - 0xfe000000) >>> 0;
const fitSig = new TextDecoder().decode(romBytes.subarray(fitOff, fitOff + 8));
if (fitSig !== '_FIT_   ') {
  throw new Error(`FIT pointer 0x${fitPtr.toString(16)} -> 0x${fitOff.toString(16)} bad sig: ${JSON.stringify(fitSig)}`);
}
await runCmd(uefiNeTool, ['inspect', outRom, '--output', join(outDir, 'inspect.json')]);
console.log(`VERIFIED s0-diag ROM: ${outRom} (FIT @ 0x${fitOff.toString(16)} OK)`);
