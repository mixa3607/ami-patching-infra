import { join, resolve } from 'node:path';
import type { Stage } from '../pipeline.ts';
import { BridgeBuilder } from '../tools/bridge-builder.ts';
import { UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

export class BridgeStage implements Stage {
  readonly name = 'bridge';
  readonly dependencies = ['mcodes'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('bridge requires a microcode-patched ROM');

    const output = join(context.buildDir, '80-bridge.rom');
    const componentBuildDir = join(context.buildDir, 'work/bridge/component');
    const component = resolve(context.amiDir, context.profile.bridge.component);

    console.log(`Patching bridge in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);
    const efi = await new BridgeBuilder().build(
      component,
      componentBuildDir,
      context.profile.bridge.efi,
    );
    await new UefiToolOe(context).replaceBody(
      output,
      context.profile.bridge.firmwarePath,
      efi,
    );
    return output;
  }
}
