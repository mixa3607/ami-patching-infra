import { resolve } from '@std/path';
import { parse } from '@std/yaml';
import { z } from 'zod';
import { uefiPathSchema } from './tools/uefi-path.ts';

const relativePath = z.string().min(1).refine(
  (path) => !path.startsWith('/') && !path.includes('\\') && !path.split('/').includes('..'),
  'must be a relative path below the board directory',
);
const artifactName = z.string().regex(/^[A-Za-z0-9][A-Za-z0-9_-]*$/);
const fileName = z.string().min(1).refine(
  (name) => name !== '.' && name !== '..' && !name.includes('/') && !name.includes('\\'),
  'must be a filename without directory components',
);
const byteSize = z.string().regex(/^\d+\s*(?:b|kb|mb|gb)$/i).transform((value) => {
  const [, count, unit] = /^(\d+)\s*(b|kb|mb|gb)$/i.exec(value)!;
  const units: Readonly<Record<string, number>> = {
    b: 1,
    kb: 1024,
    mb: 1024 * 1024,
    gb: 1024 * 1024 * 1024,
  };
  return Number(count) * units[unit.toLowerCase()];
}).refine((value) => Number.isSafeInteger(value) && value > 0, 'must be a positive safe size');
function artifactFileName(extension: string) {
  return fileName.refine(
    (name) => name.toLowerCase().endsWith(extension) && !name.replaceAll('{version}', '').match(/[{}]/),
    `must be a ${extension} filename using only the {version} placeholder`,
  );
}

const profileSchema = z.strictObject({
  baseRom: relativePath,
  boardRoot: relativePath,
  dmi: z.strictObject({
    smbiosPath: uefiPathSchema,
    vendorAppend: z.string(),
    versionAppend: z.string(),
  }),
  forms: z.array(z.strictObject({
    name: artifactName,
    firmwarePath: uefiPathSchema,
  })).min(1).refine(
    (forms) => new Set(forms.map((form) => form.name)).size === forms.length,
    'form names must be unique',
  ),
  logos: z.strictObject({
    annotation: z.strictObject({
      text: z.string().min(1),
      font: z.string().min(1),
      color: z.string().min(1),
      anchor: z.enum([
        'topLeft',
        'top',
        'topRight',
        'left',
        'center',
        'right',
        'bottomLeft',
        'bottom',
        'bottomRight',
      ]),
      offset: z.strictObject({ x: z.number().int(), y: z.number().int() }),
    }),
    images: z.array(z.strictObject({
      name: z.string().regex(/^[a-z0-9][a-z0-9-]*$/),
      source: relativePath,
      fontSize: z.number().int().positive(),
      firmwarePath: uefiPathSchema,
    })).min(1).refine(
      (images) => new Set(images.map((image) => image.name)).size === images.length,
      'logo names must be unique',
    ),
  }),
  nvarDefaults: z.strictObject({
    patchPattern: relativePath,
    stores: z.array(z.strictObject({
      name: artifactName,
      firmwarePath: uefiPathSchema,
    })).min(1).refine(
      (stores) => new Set(stores.map((store) => store.name)).size === stores.length,
      'NVAR store names must be unique',
    ),
  }),
  setupData: z.strictObject({
    firmwarePath: uefiPathSchema,
    patchPattern: relativePath,
  }),
  sct: z.strictObject({
    patchPattern: relativePath,
  }),
  nvramErase: z.strictObject({
    entryIds: z.array(z.string().min(1)).min(1).refine(
      (entryIds) => new Set(entryIds).size === entryIds.length,
      'NVRAM entry IDs must be unique',
    ),
  }),
  microcodes: z.strictObject({
    catalog: relativePath,
    files: z.array(fileName).min(1).refine(
      (files) => new Set(files).size === files.length,
      'microcode filenames must be unique',
    ),
    containerPath: uefiPathSchema,
    fitPath: uefiPathSchema,
  }),
  bridge: z.strictObject({
    component: relativePath,
    efi: fileName,
    firmwarePath: uefiPathSchema,
  }),
  rollback: z.strictObject({
    component: relativePath,
    dxeEfi: fileName,
    peiEfi: fileName,
    peiFlatEfi: fileName,
    dxeFirmwarePath: uefiPathSchema,
    peiFirmwarePath: uefiPathSchema,
    peiDepexPath: uefiPathSchema,
  }),
  exportBin: z.strictObject({
    romName: artifactFileName('.rom'),
  }),
  exportIso: z.strictObject({
    isoSize: byteSize,
    isoName: artifactFileName('.iso'),
    addFiles: z.array(z.strictObject({
      source: relativePath,
      target: relativePath,
    })),
  }),
});

export type Profile = z.infer<typeof profileSchema>;

export async function loadProfile(path: string): Promise<Profile> {
  return profileSchema.parse(parse(await Deno.readTextFile(path)));
}

export function resolveProfilePath(
  boardDir: string,
  pattern: string,
  variables: Readonly<Record<string, string>> = {},
): string {
  const path = pattern.replaceAll(/\{([A-Za-z][A-Za-z0-9]*)\}/g, (placeholder, name) => {
    const value = variables[name];
    if (value === undefined) throw new Error(`Unknown profile path placeholder: ${placeholder}`);
    return value;
  });
  return resolve(boardDir, path);
}
