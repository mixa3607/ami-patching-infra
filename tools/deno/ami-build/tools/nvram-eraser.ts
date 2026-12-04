import { join } from '@std/path';
import type { BuildContext } from '../types.ts';
import { UefiToolNe } from './uefitool-ne.ts';

export class NvramEraser {
  constructor(private readonly context: BuildContext) {}

  async eraseEntries(input: string, output: string, entryIds: readonly string[]): Promise<void> {
    const entities = await new UefiToolNe(this.context).inspect(
      input,
      join(this.context.buildDir, 'work/nvram-erase.inspect.json'),
    );

    const ranges = entryIds.map((entryId) => {
      const entity = entities.get(entryId);
      if (!entity) throw new Error(`NVRAM entry not found in image: ${entryId}`);
      return { entryId, offset: entity.offset, size: entity.size };
    });
    const rom = await Deno.readFile(input);
    for (const range of ranges) {
      const end = range.offset + range.size;
      if (!Number.isSafeInteger(end) || end > rom.length) {
        throw new Error(
          `NVRAM entry ${range.entryId} is outside ROM size 0x${rom.length.toString(16)}`,
        );
      }
      rom.fill(0xff, range.offset, end);
    }
    await Deno.writeFile(output, rom);
  }
}
