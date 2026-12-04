import { parse } from '@std/yaml';
import { z } from 'zod';

const relativePath = z.string().min(1).refine(
  (p) => !p.startsWith('/') && !p.includes('\\') && !p.split('/').includes('..'),
  'must be a clean relative path',
);

const fileName = z.string().min(1).refine(
  (n) => n !== '.' && n !== '..' && !n.includes('/') && !n.includes('\\'),
  'must be a plain filename',
);

const profileSchema = z.strictObject({
  baseline: z.strictObject({
    path: relativePath,
    size: z.number().int().positive(),
    sha256: z.string().regex(/^[0-9a-f]{64}$/),
  }),
  partitionsTable: relativePath,
  versionFile: relativePath,
  macFile: relativePath,
  macFallbackFile: relativePath,
  ubootEnv: z.strictObject({
    partition: fileName,
    macVariables: z.array(z.string().regex(/^[A-Za-z0-9_.]+$/)).min(1),
  }),
  firmwareInfo: z.strictObject({
    partition: fileName,
    expectedSize: z.number().int().positive(),
    fwVersion: z.string().min(1),
    fwDate: z.string().min(1),
    buildTimeTemplate: z.string().min(1),
    descTemplate: z.string().min(1),
    productId: z.string().min(1),
    releaseId: z.string().min(1),
    codebaseVersion: z.string().min(1),
  }),
  configJffs2: z.strictObject({
    partitions: z.array(fileName).min(1),
    eraseBlockSize: z.number().int().positive(),
    paddedSize: z.number().int().positive(),
    defaultShell: z.string().min(1),
    nativeKvmUsers: z.string().min(1),
    extraFiles: z.array(z.strictObject({
      source: relativePath,
      target: fileName,
    })),
  }),
  payloadSlot: z.strictObject({
    partition: fileName,
    maxSize: z.number().int().positive(),
    verifyManifestScript: relativePath,
    volumeName: z.string().min(1),
  }),
  rootFs: z.strictObject({
    partition: fileName,
    expectedSourceSize: z.number().int().positive(),
    maxSize: z.number().int().positive(),
    bootstrapScript: relativePath,
    dropZoneinfo: z.enum(['none', 'legacy', 'posix']),
    volumeName: z.string().min(1),
  }),
  untouchedPartitions: z.array(fileName),
  outputName: fileName,
});

export type MegaracProfile = z.infer<typeof profileSchema>;

export async function loadMegaracProfile(path: string): Promise<MegaracProfile> {
  return profileSchema.parse(parse(await Deno.readTextFile(path)));
}

const MAC_REGEX = /^[0-9a-fA-F]{2}(:[0-9a-fA-F]{2}){5}$/;

export function parseMacFromText(text: string, sourceLabel: string): string {
  for (const rawLine of text.split(/\r?\n/)) {
    const line = rawLine.trim();
    if (MAC_REGEX.test(line)) return line;
  }
  throw new Error(`No valid MAC address found in ${sourceLabel}`);
}

export function parseReleaseDigits(text: string): string {
  const digits = text.trim();
  if (!/^[0-9]{2}$/.test(digits)) {
    throw new Error(`Release version must be exactly two digits, got: ${JSON.stringify(digits)}`);
  }
  return digits;
}

export function renderFirmwareInfo(
  config: MegaracProfile['firmwareInfo'],
  releaseDigits: string,
): Uint8Array<ArrayBuffer> {
  const buildTime = config.buildTimeTemplate.replaceAll('{ver}', releaseDigits);
  const desc = config.descTemplate.replaceAll('{ver}', releaseDigits);
  const text = [
    `FW_VERSION=${config.fwVersion}`,
    `FW_DATE=${config.fwDate}`,
    `FW_BUILDTIME=${buildTime}`,
    `FW_DESC=${desc}`,
    `FW_PRODUCTID=${config.productId}`,
    `FW_RELEASEID=${config.releaseId}`,
    `FW_CODEBASEVERSION=${config.codebaseVersion}`,
    '',
  ].join('\n');
  const bytes = new TextEncoder().encode(text);
  if (bytes.length !== config.expectedSize) {
    throw new Error(
      `Rendered firmware-info is ${bytes.length} bytes, expected exactly ${config.expectedSize} bytes`,
    );
  }
  return bytes;
}
