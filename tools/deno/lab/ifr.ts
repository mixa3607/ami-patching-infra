import { join } from '@std/path';
import { parse as parseYaml, stringify as stringifyYaml } from '@std/yaml';
import { repoRoot } from './config.ts';

export const BSL_BRIDGE_GUID = '3f143cec-91e2-4b9a-90f3-ce93556a1d42';
export const BSL_STATE_NAME = 'BiosStateLabState';
export const BSL_REQUEST_NAME = 'BiosStateLabRequest';
export const BSL_RESULT_NAME = 'BiosStateLabResult';

export const BSL_REQUEST_FLAG_AUTO_RESET = 0x00000001;
export const BSL_REQUEST_FLAG_AUTO_WARM_RESET = 0x00000002;
export const BSL_RESULT_FLAG_DID_RESET = 0x00000001;

export interface IfrVarStore {
  id: number;
  name: string;
  guid: string;
  size: number;
  attributes: number | null;
}

export interface IfrOption {
  label: string;
  value: number;
  isDefault: boolean;
  isMfgDefault: boolean;
}

export interface IfrQuestion {
  formFile: string;
  formSetTitle: string;
  formTitle: string;
  questionId: number;
  type: 'OneOf' | 'Numeric' | 'CheckBox';
  prompt: string;
  help: string;
  varStoreName: string;
  varStoreGuid: string;
  offset: number;
  width: number;
  min: number | null;
  max: number | null;
  step: number | null;
  defaultValue: number | null;
  options: IfrOption[];
}

export interface IfrRegistry {
  varStores: Map<string, IfrVarStore>;
  questions: IfrQuestion[];
}

interface RawIfrOp {
  depth: number;
  opcode: string;
  scope_start?: boolean;
  fields: Record<string, unknown>;
}

interface RawIfrJson {
  operations: RawIfrOp[];
}

function textField(val: unknown): string {
  if (val && typeof val === 'object' && 'text' in val && typeof (val as { text: unknown }).text === 'string') {
    return (val as { text: string }).text;
  }
  return '';
}

function numericValueField(val: unknown): number | null {
  if (typeof val === 'number') return val;
  if (val && typeof val === 'object' && 'value' in val && typeof (val as { value: unknown }).value === 'number') {
    return (val as { value: number }).value;
  }
  return null;
}

export function parseIfrJson(formFile: string, raw: RawIfrJson): {
  varStores: IfrVarStore[];
  questions: IfrQuestion[];
} {
  const varStoreById = new Map<number, IfrVarStore>();
  const varStores: IfrVarStore[] = [];
  const questions: IfrQuestion[] = [];

  let formSetTitle = formFile;
  let formTitle = formFile;
  let activeQuestion: { depth: number; q: IfrQuestion } | null = null;

  for (const op of raw.operations) {
    const f = op.fields ?? {};

    if (op.opcode === 'End') {
      if (activeQuestion && op.depth <= activeQuestion.depth) {
        activeQuestion = null;
      }
      continue;
    }

    if (activeQuestion && op.depth <= activeQuestion.depth) {
      activeQuestion = null;
    }

    if (op.opcode === 'FormSet') {
      formSetTitle = textField(f.title) || formFile;
      continue;
    }

    if (op.opcode === 'Form') {
      formTitle = textField(f.title) || formSetTitle;
      continue;
    }

    if (op.opcode === 'VarStore' || op.opcode === 'VarStoreEfi') {
      const id = Number(f.varstore_id ?? 0);
      const name = String(f.name ?? '');
      const guid = String(f.guid ?? '').toLowerCase();
      const size = Number(f.size ?? 0);
      const attributes = typeof f.attributes === 'number' ? f.attributes : null;
      if (id > 0 && name && guid) {
        const vs: IfrVarStore = { id, name, guid, size, attributes };
        varStoreById.set(id, vs);
        varStores.push(vs);
      }
      continue;
    }

    if (op.opcode === 'OneOfOption' && activeQuestion) {
      const val = numericValueField(f.value);
      if (val !== null) {
        const isDefault = Boolean(f.default);
        const isMfgDefault = Boolean(f.mfg_default);
        activeQuestion.q.options.push({
          label: textField(f.option),
          value: val,
          isDefault,
          isMfgDefault,
        });
        if (isDefault && activeQuestion.q.defaultValue === null) {
          activeQuestion.q.defaultValue = val;
        }
      }
      continue;
    }

    if (op.opcode === 'Default' && activeQuestion) {
      const defaultId = Number(f.default_id ?? 0);
      const val = numericValueField(f.value);
      if (defaultId === 0 && val !== null) {
        activeQuestion.q.defaultValue = val;
      }
      continue;
    }

    if (op.opcode === 'OneOf' || op.opcode === 'Numeric' || op.opcode === 'CheckBox') {
      const varStoreId = Number(f.varstore_id ?? 0);
      const store = varStoreById.get(varStoreId);
      const offset = typeof f.var_offset === 'number' ? f.var_offset : null;
      if (!store || offset === null) continue;

      const mms = (f.min_max_step && typeof f.min_max_step === 'object')
        ? f.min_max_step as { min?: number; max?: number; step?: number; size_bits?: number }
        : null;
      const sizeBits = op.opcode === 'CheckBox' ? 8 : Number(mms?.size_bits ?? 8);
      const width = Math.max(1, Math.floor(sizeBits / 8));

      const q: IfrQuestion = {
        formFile,
        formSetTitle,
        formTitle,
        questionId: Number(f.question_id ?? 0),
        type: op.opcode,
        prompt: textField(f.prompt),
        help: textField(f.help),
        varStoreName: store.name,
        varStoreGuid: store.guid,
        offset,
        width,
        min: typeof mms?.min === 'number' ? mms.min : (op.opcode === 'CheckBox' ? 0 : null),
        max: typeof mms?.max === 'number' ? mms.max : (op.opcode === 'CheckBox' ? 1 : null),
        step: typeof mms?.step === 'number' ? mms.step : null,
        defaultValue: op.opcode === 'CheckBox' && typeof f.default === 'boolean' ? (f.default ? 1 : 0) : null,
        options: op.opcode === 'CheckBox'
          ? [
            { label: 'Disabled', value: 0, isDefault: f.default === false, isMfgDefault: f.mfg_default === false },
            { label: 'Enabled', value: 1, isDefault: f.default === true, isMfgDefault: f.mfg_default === true },
          ]
          : [],
      };
      questions.push(q);
      if (op.scope_start) {
        activeQuestion = { depth: op.depth, q };
      }
    }
  }

  return { varStores, questions };
}

interface AmiProfileLite {
  baseRom: string;
  forms: Array<{ name: string; firmwarePath: unknown[] }>;
}

export async function loadOrBuildIfrRegistry(
  opts: { cacheDir?: string; rebuild?: boolean } = {},
): Promise<IfrRegistry> {
  const root = repoRoot();
  const amiDir = join(root, 'firmware/ami-bios');
  const cacheDir = opts.cacheDir ?? join(amiDir, 'build/.ifr-cache');
  const profileRaw = await Deno.readTextFile(join(amiDir, 'profile.yaml'));
  const profile = parseYaml(profileRaw) as AmiProfileLite;

  await Deno.mkdir(cacheDir, { recursive: true });

  const jsonPaths = profile.forms.map((f) => ({
    name: f.name,
    sctPath: join(cacheDir, `${f.name}.sct`),
    jsonPath: join(cacheDir, `${f.name}.sct.0.0.uefi.ifr.json`),
  }));

  let needExtract = Boolean(opts.rebuild);
  if (!needExtract) {
    for (const item of jsonPaths) {
      try {
        await Deno.stat(item.jsonPath);
      } catch {
        needExtract = true;
        break;
      }
    }
  }

  if (needExtract) {
    const neCli = join(root, 'tools/uefitool-ne-cli/install/uefitool-ne-cli');
    const ifrExe = join(root, 'vendor/ifrextractor/install/ifrextractor');
    const baseRom = join(root, profile.baseRom);
    const manifestPath = join(cacheDir, 'extract-manifest.yaml');
    await Deno.writeTextFile(
      manifestPath,
      stringifyYaml({
        schema_version: 1,
        outputs: profile.forms.map((form) => ({
          path: form.firmwarePath,
          output: `${form.name}.sct`,
          outputMode: 'section',
        })),
      }),
    );

    const extRes = await new Deno.Command(neCli, {
      args: ['extract', baseRom, manifestPath, cacheDir],
      stdout: 'piped',
      stderr: 'piped',
    }).output();
    if (extRes.code !== 0) {
      throw new Error(`uefitool-ne-cli extract failed: ${new TextDecoder().decode(extRes.stderr)}`);
    }

    for (const item of jsonPaths) {
      const ifrRes = await new Deno.Command(ifrExe, {
        args: [item.sctPath, 'json'],
        stdout: 'piped',
        stderr: 'piped',
      }).output();
      if (ifrRes.code !== 0) {
        throw new Error(`ifrextractor failed on ${item.name}: ${new TextDecoder().decode(ifrRes.stderr)}`);
      }
    }
  }

  const varStores = new Map<string, IfrVarStore>();
  const questions: IfrQuestion[] = [];
  for (const item of jsonPaths) {
    const raw = JSON.parse(await Deno.readTextFile(item.jsonPath)) as RawIfrJson;
    const parsed = parseIfrJson(item.name, raw);
    for (const vs of parsed.varStores) {
      varStores.set(`${vs.name}:${vs.guid}`, vs);
    }
    questions.push(...parsed.questions);
  }
  return { varStores, questions };
}

// --- UEFI GUID little-endian binary helpers ---

export function guidToBytesLE(guid: string): Uint8Array {
  const clean = guid.replace(/-/g, '').toLowerCase();
  if (!/^[0-9a-f]{32}$/.test(clean)) {
    throw new Error(`Invalid GUID: ${guid}`);
  }
  const bytes = new Uint8Array(16);
  const view = new DataView(bytes.buffer);
  view.setUint32(0, parseInt(clean.slice(0, 8), 16), true);
  view.setUint16(4, parseInt(clean.slice(8, 12), 16), true);
  view.setUint16(6, parseInt(clean.slice(12, 16), 16), true);
  for (let i = 0; i < 8; i++) {
    bytes[8 + i] = parseInt(clean.slice(16 + i * 2, 18 + i * 2), 16);
  }
  return bytes;
}

export function bytesLEToGuid(bytes: Uint8Array, offset = 0): string {
  const view = new DataView(bytes.buffer, bytes.byteOffset + offset, 16);
  const d1 = view.getUint32(0, true).toString(16).padStart(8, '0');
  const d2 = view.getUint16(4, true).toString(16).padStart(4, '0');
  const d3 = view.getUint16(6, true).toString(16).padStart(4, '0');
  const d4a = Array.from(bytes.slice(offset + 8, offset + 10))
    .map((b) => b.toString(16).padStart(2, '0'))
    .join('');
  const d4b = Array.from(bytes.slice(offset + 10, offset + 16))
    .map((b) => b.toString(16).padStart(2, '0'))
    .join('');
  return `${d1}-${d2}-${d3}-${d4a}-${d4b}`;
}

export function encodeUtf16LE(str: string): Uint8Array {
  const out = new Uint8Array(str.length * 2);
  const view = new DataView(out.buffer);
  for (let i = 0; i < str.length; i++) {
    view.setUint16(i * 2, str.charCodeAt(i), true);
  }
  return out;
}

export function decodeUtf16LE(bytes: Uint8Array): string {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let out = '';
  for (let i = 0; i + 1 < bytes.byteLength; i += 2) {
    out += String.fromCharCode(view.getUint16(i, true));
  }
  return out;
}

// --- BiosStateLabBridge binary protocol (BSLSTATE / BSLREQ01 / BSLRES01) ---

export interface BslStateEntry {
  name: string;
  guid: string;
  attributes: number;
  status: bigint;
  data: Uint8Array;
}

export interface BslRequestWrite {
  name: string;
  guid: string;
  offset: number;
  data: Uint8Array;
}

export interface BslResultDecoded {
  version: number;
  flags: number;
  didReset: boolean;
  overallStatus: bigint;
  entries: Array<{ requestIndex: number; status: bigint }>;
}

export function decodeBslState(payload: Uint8Array): BslStateEntry[] {
  if (payload.length < 24) {
    throw new Error(`BSLSTATE payload too short (${payload.length} bytes)`);
  }
  const magic = new TextDecoder().decode(payload.slice(0, 8));
  const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
  const version = view.getUint32(8, true);
  const entryCount = view.getUint32(12, true);
  const totalSize = view.getUint32(16, true);
  if (magic !== 'BSLSTATE' || version !== 1 || totalSize > payload.length) {
    throw new Error(`Unsupported BSLSTATE header (magic=${magic}, version=${version}, totalSize=${totalSize})`);
  }

  let pos = 24;
  const entries: BslStateEntry[] = [];
  for (let i = 0; i < entryCount; i++) {
    if (pos + 36 > totalSize) {
      throw new Error(`Truncated BSLSTATE entry ${i}`);
    }
    const guid = bytesLEToGuid(payload, pos);
    const attributes = view.getUint32(pos + 16, true);
    const nameBytes = view.getUint32(pos + 20, true);
    const dataBytes = view.getUint32(pos + 24, true);
    const status = view.getBigUint64(pos + 28, true);
    pos += 36;
    if ((nameBytes & 1) !== 0 || pos + nameBytes + dataBytes > totalSize) {
      throw new Error(`Invalid BSLSTATE entry ${i} lengths (name=${nameBytes}, data=${dataBytes})`);
    }
    const name = decodeUtf16LE(payload.subarray(pos, pos + nameBytes));
    pos += nameBytes;
    const data = payload.slice(pos, pos + dataBytes);
    pos += dataBytes;
    entries.push({ name, guid, attributes, status, data });
  }
  return entries;
}

export function encodeBslRequest(writes: readonly BslRequestWrite[], flags = 0): Uint8Array {
  const chunks: Uint8Array[] = [];
  let bodyLen = 0;

  for (const w of writes) {
    const nameBytes = encodeUtf16LE(w.name);
    const entryHeader = new Uint8Array(28);
    entryHeader.set(guidToBytesLE(w.guid), 0);
    const view = new DataView(entryHeader.buffer);
    view.setUint32(16, nameBytes.length, true);
    view.setUint32(20, w.offset, true);
    view.setUint32(24, w.data.length, true);
    chunks.push(entryHeader, nameBytes, w.data);
    bodyLen += entryHeader.length + nameBytes.length + w.data.length;
  }

  const totalSize = 24 + bodyLen;
  const out = new Uint8Array(totalSize);
  out.set(new TextEncoder().encode('BSLREQ01'), 0);
  const view = new DataView(out.buffer);
  view.setUint32(8, 1, true); // Version
  view.setUint32(12, writes.length, true); // EntryCount
  view.setUint32(16, totalSize, true); // TotalSize
  view.setUint32(20, flags >>> 0, true); // Flags

  let pos = 24;
  for (const chunk of chunks) {
    out.set(chunk, pos);
    pos += chunk.length;
  }
  return out;
}

export function decodeBslResult(payload: Uint8Array): BslResultDecoded {
  if (payload.length < 32) {
    throw new Error(`BSLRES01 payload too short (${payload.length} bytes)`);
  }
  const magic = new TextDecoder().decode(payload.slice(0, 8));
  const view = new DataView(payload.buffer, payload.byteOffset, payload.byteLength);
  const version = view.getUint32(8, true);
  const entryCount = view.getUint32(12, true);
  const totalSize = view.getUint32(16, true);
  const flags = view.getUint32(20, true);
  const overallStatus = view.getBigUint64(24, true);
  if (magic !== 'BSLRES01' || version !== 1 || totalSize > payload.length || totalSize !== 32 + entryCount * 12) {
    throw new Error(`Unsupported BSLRES01 header (magic=${magic}, version=${version}, totalSize=${totalSize})`);
  }
  const entries: Array<{ requestIndex: number; status: bigint }> = [];
  for (let i = 0; i < entryCount; i++) {
    const off = 32 + i * 12;
    entries.push({
      requestIndex: view.getUint32(off, true),
      status: view.getBigUint64(off + 4, true),
    });
  }
  return {
    version,
    flags,
    didReset: (flags & BSL_RESULT_FLAG_DID_RESET) !== 0,
    overallStatus,
    entries,
  };
}

export function readUintLE(bytes: Uint8Array, offset: number, width: number): number {
  let value = 0;
  for (let i = 0; i < width; i++) {
    value += bytes[offset + i] * (2 ** (8 * i));
  }
  return value;
}

export function encodeUintLE(value: number, width: number): Uint8Array {
  if (!Number.isInteger(value) || value < 0 || value >= 2 ** (8 * width)) {
    throw new Error(`Value ${value} does not fit in ${width}-byte unsigned integer`);
  }
  const out = new Uint8Array(width);
  let v = value;
  for (let i = 0; i < width; i++) {
    out[i] = v & 0xff;
    v = Math.floor(v / 256);
  }
  return out;
}
