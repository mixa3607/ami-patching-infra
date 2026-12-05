import { join, resolve } from '@std/path';
import { requireFile, run, type Stage } from '@imb760/lib';
import { genfwFixupIa32 } from '../tools/genfw-fixup.ts';
import { UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

// PEI depex: PUSH gEfiPeiReadOnlyVariable2PpiGuid (2AB86EF5-ECB5-4134-B556-3854CA1FE1B4) END
// Dispatches OememPei (last PEIM in FV 61C0F511) right after NvramPei and PeiIpmiInitialize,
// and guaranteed before UncoreInitPeim (MRC) runs on the next pass.
const PEI_DEPEX_READ_ONLY_VAR2 = new Uint8Array([
  0x02, // EFI_DEP_PUSH
  0xf5,
  0x6e,
  0xb8,
  0x2a,
  0xb5,
  0xec,
  0x34,
  0x41,
  0xb5,
  0x56,
  0x38,
  0x54,
  0xca,
  0x1f,
  0xe1,
  0xb4,
  0x08, // EFI_DEP_END
]);

export class RollbackStage implements Stage<BuildContext> {
  readonly name = 'rollback';
  readonly dependencies = ['bridge'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('rollback requires a bridge-patched ROM');

    const output = join(context.buildDir, '85-rollback.rom');
    const workDir = join(context.buildDir, 'work/rollback');
    const componentBuildDir = join(workDir, 'component');
    const cfg = context.profile.rollback;
    const component = resolve(context.amiDir, cfg.component);
    const dxeEfi = join(componentBuildDir, cfg.dxeEfi);
    const peiEfi = join(componentBuildDir, cfg.peiEfi);
    const peiFlatEfi = join(componentBuildDir, cfg.peiFlatEfi);
    const depexBin = join(workDir, 'pei.depex');

    console.log(`Patching rollback PEI/DXE in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);
    await Deno.mkdir(workDir, { recursive: true });

    await requireFile(join(component, 'Makefile'), 'rollback Makefile');
    await run('make', ['-C', component, `BUILD_DIR=${componentBuildDir}`, 'clean', 'all']);
    await requireFile(dxeEfi, 'built rollback DXE EFI');
    await requireFile(peiEfi, 'built rollback PEI EFI');

    const peiRaw = await Deno.readFile(peiEfi);
    let peiFlat = genfwFixupIa32(peiRaw);
    // Keep OememPei's exact original FFS size so the adjacent FIT table (B52282EE at 0x01DD9B68,
    // referenced by hardware pointer 0xFFFFFFC0 -> 0xFFDD9B80) NEVER shifts by even 1 byte!
    // Original OememPei: depex body = 72B (4+72=76B), PE32 body = 2208B -> total section bytes = 2284B.
    // Our depex body = 18B (4+18=22B -> padded to 24B), so PE32 body = 2260B keeps the exact FFS size.
    const TARGET_PEI_PE32_BYTES = 2260;
    if (peiFlat.length > TARGET_PEI_PE32_BYTES) {
      throw new Error(
        `BiosStateRollbackPei.flat.efi (${peiFlat.length}B) exceeds ${TARGET_PEI_PE32_BYTES}B budget; would shift FIT table!`,
      );
    }
    if (peiFlat.length < TARGET_PEI_PE32_BYTES) {
      const padded = new Uint8Array(TARGET_PEI_PE32_BYTES);
      padded.set(peiFlat, 0);
      peiFlat = padded;
    }
    await Deno.writeFile(peiFlatEfi, peiFlat);
    await Deno.writeFile(depexBin, PEI_DEPEX_READ_ONLY_VAR2);

    const editor = new UefiToolOe(context);
    await editor.replaceBodies(output, [
      { name: 'rollback-dxe', path: cfg.dxeFirmwarePath, input: dxeEfi },
      { name: 'rollback-pei-pe32', path: cfg.peiFirmwarePath, input: peiFlatEfi },
      { name: 'rollback-pei-depex', path: cfg.peiDepexPath, input: depexBin },
    ]);

    return output;
  }
}
