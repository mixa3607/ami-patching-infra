import { basename, dirname, isAbsolute, join, relative, SEPARATOR as sep } from '@std/path';
import { stringify } from '@std/yaml';
import { requireFile, run } from '@imb760/lib';
import { z } from 'zod';
import type { BuildContext } from '../types.ts';
import { type UefiPath, uefiPathSchema } from './uefi-path.ts';

const inspectionSchema = z.object({
  entities: z.record(
    z.string(),
    z.object({
      body_size: z.number().int().nonnegative(),
      header_size: z.number().int().nonnegative(),
      kind: z.string().min(1),
      offset: z.number().int().nonnegative(),
      path: z.unknown().optional(),
      size: z.number().int().positive(),
      subtype: z.string(),
    }).passthrough(),
  ),
}).passthrough();

export interface FirmwareEntity {
  bodySize: number;
  headerSize: number;
  kind: string;
  offset: number;
  path?: UefiPath;
  size: number;
  subtype: string;
}

export interface FirmwareTarget {
  name: string;
  path: UefiPath;
}

export interface FirmwareExtraction {
  mode: 'body' | 'section';
  output: string;
  path: UefiPath;
}

export class UefiToolNe {
  readonly #executable: string;

  constructor(private readonly context: BuildContext) {
    this.#executable = join(context.repoRoot, 'tools/uefitool-ne-cli/install/uefitool-ne-cli');
  }

  async extractBody(image: string, path: UefiPath, output: string): Promise<void> {
    await this.extract(image, dirname(output), [{ path, output, mode: 'body' }]);
  }

  async extractSection(image: string, path: UefiPath, output: string): Promise<void> {
    await this.extract(image, dirname(output), [{ path, output, mode: 'section' }]);
  }

  async extract(
    image: string,
    destination: string,
    extractions: readonly FirmwareExtraction[],
  ): Promise<void> {
    if (extractions.length === 0) throw new Error('UEFI extraction list must not be empty');
    await requireFile(this.#executable, 'uefitool-ne-cli');

    const outputs = extractions.map((extraction) => {
      const output = relative(destination, extraction.output);
      if (!output || isAbsolute(output) || output.split(sep)[0] === '..') {
        throw new Error(
          `UEFI extraction output must be below ${destination}: ${extraction.output}`,
        );
      }
      return output;
    });
    if (new Set(outputs).size !== outputs.length) {
      throw new Error('UEFI extraction outputs must be unique');
    }

    const token = crypto.randomUUID();
    const manifest = join(
      this.context.buildDir,
      'work/uefitool-ne',
      `${basename(image)}-${token}.yaml`,
    );
    await Deno.mkdir(destination, { recursive: true });
    await Deno.mkdir(dirname(manifest), { recursive: true });
    await Deno.writeTextFile(
      manifest,
      stringify({
        schema_version: 1,
        outputs: extractions.map((extraction, index) => ({
          path: extraction.path,
          output: outputs[index],
          outputMode: extraction.mode,
        })),
      }),
    );
    await run(this.#executable, ['extract', image, manifest, destination]);
  }

  async inspect(
    image: string,
    output: string,
    options: { addPaths?: boolean } = {},
  ): Promise<ReadonlyMap<string, FirmwareEntity>> {
    await requireFile(this.#executable, 'uefitool-ne-cli');
    await Deno.mkdir(dirname(output), { recursive: true });
    await run(
      this.#executable,
      ['inspect', image, ...(options.addPaths ? ['--add-paths'] : []), '--output', output],
    );

    const document = inspectionSchema.parse(JSON.parse(await Deno.readTextFile(output)));
    return new Map(
      Object.entries(document.entities).map(([id, entity]) => {
        const path = uefiPathSchema.safeParse(entity.path);
        return [id, {
          bodySize: entity.body_size,
          headerSize: entity.header_size,
          kind: entity.kind,
          offset: entity.offset,
          path: path.success ? path.data : undefined,
          size: entity.size,
          subtype: entity.subtype,
        }];
      }),
    );
  }

  async resolvePaths(
    image: string,
    output: string,
    targets: readonly FirmwareTarget[],
  ): Promise<ReadonlyMap<string, FirmwareEntity>> {
    const entities = await this.inspect(image, output, { addPaths: true });

    const resolved = new Map<string, FirmwareEntity>();
    for (const target of targets) {
      const matches = [...entities.values()].filter((entity) =>
        entity.path && pathMatches(target.path, entity.path, entity)
      );
      if (matches.length !== 1) {
        throw new Error(`${target.name} path resolved to ${matches.length} firmware entities`);
      }
      resolved.set(target.name, matches[0]);
    }
    return resolved;
  }
}

function pathMatches(expected: UefiPath, actual: UefiPath, entity: FirmwareEntity): boolean {
  if (expected.length !== actual.length) return false;
  for (const [index, expectedPart] of expected.entries()) {
    const actualPart = actual[index];
    if (expectedPart.kind !== actualPart.kind) return false;
    if (expectedPart.index !== undefined && expectedPart.index !== actualPart.index) return false;
    if (
      'guid' in expectedPart &&
      (!('guid' in actualPart) || expectedPart.guid.toLowerCase() !== actualPart.guid.toLowerCase())
    ) {
      return false;
    }
    if (
      'fsGuid' in expectedPart &&
      (!('fsGuid' in actualPart) ||
        expectedPart.fsGuid.toLowerCase() !== actualPart.fsGuid.toLowerCase())
    ) {
      return false;
    }
    if ('subtype' in expectedPart && expectedPart.subtype !== undefined) {
      const actualSubtype = 'subtype' in actualPart ? actualPart.subtype : undefined;
      if (actualSubtype !== undefined && expectedPart.subtype !== actualSubtype) return false;
      if (index === expected.length - 1 && expectedPart.subtype !== entity.subtype) return false;
    }
  }
  return true;
}
