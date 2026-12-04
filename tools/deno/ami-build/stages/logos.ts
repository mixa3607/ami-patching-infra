import { join, resolve } from '@std/path';
import type { Stage } from '@imb760/lib';
import { ImageMagick } from '../tools/imagemagick.ts';
import { type FirmwareReplacement, UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

export class LogosStage implements Stage<BuildContext> {
  readonly name = 'logos';
  readonly dependencies = ['dmi'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('logos requires a DMI-patched ROM');

    const output = join(context.buildDir, '20-logos.rom');
    const workDir = join(context.buildDir, 'work/logos');
    const imageMagick = new ImageMagick();
    const editor = new UefiToolOe(context);
    const annotation = context.profile.logos.annotation;
    const replacements: FirmwareReplacement[] = [];

    console.log(`Patching logos in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);

    for (const logo of context.profile.logos.images) {
      const rendered = join(workDir, `${logo.name}.bmp`);
      await imageMagick.annotateBmpV3(resolve(context.boardDir, logo.source), rendered, {
        ...annotation,
        fontSize: logo.fontSize,
        text: annotation.text.replaceAll('{version}', context.version),
      });
      replacements.push({ name: logo.name, path: logo.firmwarePath, input: rendered });
    }

    await editor.replaceBodies(output, replacements);
    return output;
  }
}
