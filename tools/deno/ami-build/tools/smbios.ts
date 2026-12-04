import type { BuildContext } from '../types.ts';
import { UefiModTool } from './uefi-mod-tools.ts';

export interface BiosInformation {
  vendor: string;
  version: string;
  [key: string]: unknown;
}

interface SmbiosStructure {
  structureHandle?: unknown;
  structureType?: unknown;
}

export class SmbiosTool extends UefiModTool {
  constructor(context: BuildContext) {
    super(context);
  }

  async tableToJson(input: string, output: string): Promise<void> {
    await this.#execute(['table2json', '--input', input, '--output', output]);
  }

  async biosInformation(table: string, output: string): Promise<BiosInformation> {
    const handle = await this.#biosHandle(table);
    await this.#execute([
      'extract-struct',
      '--input',
      table,
      '--handle',
      handle,
      '--output',
      output,
    ]);
    const bios = JSON.parse(await Deno.readTextFile(output)) as BiosInformation;
    if (typeof bios.vendor !== 'string' || typeof bios.version !== 'string') {
      throw new Error('SMBIOS BiosInformation has no string vendor or version');
    }
    return bios;
  }

  async replaceBiosInformation(
    table: string,
    bios: BiosInformation,
    source: string,
    output: string,
  ): Promise<void> {
    await Deno.writeTextFile(source, JSON.stringify(bios, null, 2) + '\n');
    await this.#execute([
      'inject-struct',
      '--input',
      table,
      '--struct',
      source,
      '--output',
      output,
    ]);
  }

  async jsonToTable(input: string, output: string): Promise<void> {
    await this.#execute(['json2table', '--input', input, '--output', output]);
  }

  async #execute(args: string[]): Promise<void> {
    await this.invoke(['smbios', ...args]);
  }

  async #biosHandle(table: string): Promise<string> {
    const dump = JSON.parse(await Deno.readTextFile(table)) as { structures?: SmbiosStructure[] };
    const bios = dump.structures?.find((structure) => structure.structureType === 'BiosInformation');
    if (!bios || bios.structureHandle === undefined) {
      throw new Error('SMBIOS table has no BiosInformation structure');
    }
    return String(bios.structureHandle);
  }
}
