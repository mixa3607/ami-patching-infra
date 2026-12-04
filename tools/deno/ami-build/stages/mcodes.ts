import { join, resolve } from 'node:path';
import type { Stage } from '../pipeline.ts';
import { requireFile } from '../tools/command.ts';
import { MicrocodeTool } from '../tools/microcode.ts';
import { UefiToolNe } from '../tools/uefitool-ne.ts';
import { UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

export class McodesStage implements Stage {
  readonly name = 'mcodes';
  readonly dependencies = ['nvram-erase'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('mcodes requires an NVRAM-erased ROM');

    const output = join(context.buildDir, '70-mcodes.rom');
    const workDir = join(context.buildDir, 'work/mcodes');
    const extractedDir = join(workDir, 'extracted');
    const container = join(extractedDir, 'container.bin');
    const fit = join(extractedDir, 'fit.bin');
    const catalog = resolve(context.repoRoot, context.profile.microcodes.catalog);
    const microcodes = context.profile.microcodes.files.map((file) => resolve(catalog, file));
    for (const microcode of microcodes) await requireFile(microcode, 'microcode');

    console.log(`Patching microcodes in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);

    const reader = new UefiToolNe(context);
    const entities = await reader.resolvePaths(
      output,
      join(workDir, 'inspect.json'),
      [
        { name: 'microcode container', path: context.profile.microcodes.containerPath },
        { name: 'FIT', path: context.profile.microcodes.fitPath },
      ],
    );
    const containerEntity = entities.get('microcode container')!;
    for (const [name, entity] of entities) {
      if (entity.kind !== 'file' || entity.subtype !== 'raw') {
        throw new Error(`${name} path must resolve to a raw file`);
      }
    }

    const romSize = (await Deno.stat(output)).size;
    if (romSize > 0x1_0000_0000) {
      throw new Error('ROM is too large for the 32-bit flash address formula');
    }
    const containerOffset = containerEntity.offset + containerEntity.headerSize;
    const baseAddress = 0x1_0000_0000 - romSize + containerOffset;
    await reader.extract(output, extractedDir, [
      {
        path: context.profile.microcodes.containerPath,
        output: container,
        mode: 'body',
      },
      { path: context.profile.microcodes.fitPath, output: fit, mode: 'body' },
    ]);
    const patched = await new MicrocodeTool(context).patch(
      container,
      fit,
      microcodes,
      baseAddress,
      workDir,
    );
    await new UefiToolOe(context).replaceBodies(output, [
      {
        name: 'microcode container',
        path: context.profile.microcodes.containerPath,
        input: patched.container,
      },
      { name: 'FIT', path: context.profile.microcodes.fitPath, input: patched.fit },
    ]);
    return output;
  }
}
