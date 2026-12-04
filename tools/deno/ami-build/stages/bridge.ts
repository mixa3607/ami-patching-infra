import { join, resolve } from '@std/path';
import { requireFile, run, type Stage } from '@imb760/lib';
import { UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

export class BridgeStage implements Stage<BuildContext> {
  readonly name = 'bridge';
  readonly dependencies = ['mcodes'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('bridge requires a microcode-patched ROM');

    const output = join(context.buildDir, '80-bridge.rom');
    const componentBuildDir = join(context.buildDir, 'work/bridge/component');
    const component = resolve(context.amiDir, context.profile.bridge.component);
    const efi = join(componentBuildDir, context.profile.bridge.efi);

    console.log(`Patching bridge in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);

    await requireFile(join(component, 'Makefile'), 'bridge Makefile');
    await run('make', ['-C', component, `BUILD_DIR=${componentBuildDir}`, 'clean', 'all']);
    await requireFile(efi, 'built bridge EFI');

    await new UefiToolOe(context).replaceBody(output, context.profile.bridge.firmwarePath, efi);
    return output;
  }
}
