import { join } from '@std/path';
import type { Stage } from '@imb760/lib';
import { SmbiosTool } from '../tools/smbios.ts';
import { UefiToolNe } from '../tools/uefitool-ne.ts';
import { UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

export class DmiStage implements Stage<BuildContext> {
  readonly name = 'dmi';
  readonly dependencies = ['prepare'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('dmi requires a prepared ROM');

    const output = join(context.buildDir, '10-dmi.rom');
    const workDir = join(context.buildDir, 'work/dmi');
    const files = {
      bios: join(workDir, 'bios.json'),
      patchedBios: join(workDir, 'bios-patched.json'),
      patchedTable: join(workDir, 'table-patched.json'),
      table: join(workDir, 'table-source.bin'),
      tableJson: join(workDir, 'table.json'),
      tablePatched: join(workDir, 'table.bin'),
    };
    const reader = new UefiToolNe(context);
    const smbios = new SmbiosTool(context);
    const editor = new UefiToolOe(context);

    console.log(`Patching DMI in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);

    await reader.extractBody(output, context.profile.dmi.smbiosPath, files.table);
    await smbios.tableToJson(files.table, files.tableJson);
    const bios = await smbios.biosInformation(files.tableJson, files.bios);
    bios.vendor += context.profile.dmi.vendorAppend;
    bios.version += context.profile.dmi.versionAppend.replaceAll('{version}', context.version);
    await smbios.replaceBiosInformation(
      files.tableJson,
      bios,
      files.patchedBios,
      files.patchedTable,
    );
    await smbios.jsonToTable(files.patchedTable, files.tablePatched);
    await editor.replaceBody(output, context.profile.dmi.smbiosPath, files.tablePatched);
    return output;
  }
}
