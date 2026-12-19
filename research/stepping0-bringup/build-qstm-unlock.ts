#!/usr/bin/env -S deno run --allow-read --allow-write --allow-run

import { dirname, fromFileUrl, join, resolve } from '@std/path';
import { stringify } from '@std/yaml';
import { genfwFixupIa32 } from '../../tools/deno/ami-build/tools/genfw-fixup.ts';

const scriptDir = dirname(fromFileUrl(import.meta.url));
const repoRoot = resolve(scriptDir, '../..');
const baseRom = resolve(
  repoRoot,
  'firmware/ami-bios/build/s0-clean/IMB760_BIOS_AMI_mixa3607_mod-s0-clean.rom',
);
const uncorePe32Orig = resolve(
  repoRoot,
  'extracted/ami-bios/output/ami-bios.bin.dump/5 BIOS region/6 61C0F511-A691-4F54-974F-B9A42172CE53/13 UncoreInitPeim/1 PE32 image section/body.bin',
);
const outDir = resolve(repoRoot, 'firmware/ami-bios/build/qstm-unlock');
const outRom = join(outDir, 'IMB760_BIOS_AMI_mixa3607_mod-qstm-unlock.rom');
const probePeiDir = join(scriptDir, 'qstm-probe-pei');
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
await runCmd('make', ['-C', probePeiDir, `BUILD_DIR=${compBuildDir}`, 'clean', 'all']);

const rawEfi = await Deno.readFile(join(compBuildDir, 'QstmProbePei.efi'));
let flatEfi = genfwFixupIa32(rawEfi);
console.log(`QstmProbePei: raw=${rawEfi.length}B flat=${flatEfi.length}B budget=${TARGET_PEI_PE32_BYTES}B`);
if (flatEfi.length > TARGET_PEI_PE32_BYTES) {
  throw new Error(`Flat PE32 (${flatEfi.length}B) exceeds ${TARGET_PEI_PE32_BYTES}B budget!`);
}
if (flatEfi.length < TARGET_PEI_PE32_BYTES) {
  const padded = new Uint8Array(TARGET_PEI_PE32_BYTES);
  padded.set(flatEfi, 0);
  flatEfi = padded;
}
const flatPath = join(compBuildDir, 'QstmProbePei.flat.efi');
await Deno.writeFile(flatPath, flatEfi);

// Patch UncoreInitPeim (3 single-byte bypasses; exact same size, zero FIT shift):
//   1. 0x8535f (sub_FFCB1937): 76 03 -> EB 03  (bypass CAPID1 DDR4-2666 software clamp)
//   2. 0xdc734 (sub_FFD08CE5): 74 05 -> EB 05  (bypass CAPID2 UPI 10.4 GT/s software check for manual 11.2 GT/s)
//   3. 0x4a29e (sub_FFC76871): 76 18 -> EB 18  (skip ODT-lookup clamp to un-rounded odd freq enum 17=DDR4-3000, fixing FTL=EF:06 on cold/fast boot)
const uncore = new Uint8Array(await Deno.readFile(uncorePe32Orig));
const assertBytes = (off: number, expected: number[], label: string) => {
  for (let i = 0; i < expected.length; i++) {
    if (uncore[off + i] !== expected[i]) {
      throw new Error(
        `${label} mismatch at 0x${(off + i).toString(16)}: got 0x${uncore[off + i].toString(16)}, expected 0x${expected[i].toString(16)}`,
      );
    }
  }
};
assertBytes(0x8535c, [0x38, 0x04, 0x37, 0x76, 0x03, 0x88, 0x04, 0x37], 'DDR4 CAPID1 clamp');
assertBytes(0xdc72d, [0xf6, 0xc2, 0x01, 0xeb, 0x02, 0x84, 0xc0, 0x74, 0x05, 0x83, 0xc8, 0xff], 'UPI CAPID2 check');
assertBytes(0x4a29b, [0x66, 0x3b, 0xd1, 0x76, 0x18, 0x80, 0xe7, 0x1f], 'ODT odd-freq clamp');

uncore[0x8535f] = 0xeb; // jbe +3 -> jmp +3
uncore[0xdc734] = 0xeb; // jz  +5 -> jmp +5
uncore[0x4a29e] = 0xeb; // jbe +0x18 -> jmp +0x18
const uncorePatchedPath = join(compBuildDir, 'UncoreInitPeim.patched.efi');
await Deno.writeFile(uncorePatchedPath, uncore);
console.log(
  `Patched UncoreInitPeim (${uncore.length}B): 0x8535f=0xEB (DDR4 CAPID1), 0xdc734=0xEB (UPI CAPID2), 0x4a29e=0xEB (ODT EF:06 fix)`,
);

const manifestPath = join(outDir, 'inject-qstm-unlock.yaml');
await Deno.writeTextFile(
  manifestPath,
  stringify({
    schema_version: 1,
    operations: [
      {
        name: 'qstm-uncore-capid-bypass',
        action: 'replace',
        path: [
          { kind: 'region', subtype: 'bios' },
          { kind: 'volume', fsGuid: '61C0F511-A691-4F54-974F-B9A42172CE53' },
          { kind: 'file', guid: 'D71C8BA4-4AF2-4D0D-B1BA-F2409F0C20D3', subtype: 'pei module' },
          { kind: 'section', subtype: 'pe32 image' },
        ],
        input: uncorePatchedPath,
        inputMode: 'body',
      },
      {
        name: 'qstm-probe-pei-pe32',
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
console.log(`VERIFIED qstm-unlock ROM: ${outRom} (FIT @ 0x${fitOff.toString(16)} OK)`);
