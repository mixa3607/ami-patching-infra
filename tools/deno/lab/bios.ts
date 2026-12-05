import { parseArgs } from '@std/cli/parse-args';
import { bmcFetch, type LabConfig, loadLabConfig, runHostShell, runHostShellOrThrow, runIpmi } from './config.ts';
import {
  BSL_BRIDGE_GUID,
  BSL_REQUEST_FLAG_AUTO_RESET,
  BSL_REQUEST_FLAG_AUTO_WARM_RESET,
  BSL_REQUEST_NAME,
  BSL_RESULT_NAME,
  BSL_STATE_NAME,
  type BslRequestWrite,
  type BslResultDecoded,
  type BslStateEntry,
  decodeBslResult,
  decodeBslState,
  encodeBslRequest,
  encodeUintLE,
  type IfrQuestion,
  type IfrRegistry,
  loadOrBuildIfrRegistry,
  readUintLE,
} from './ifr.ts';
import { collectLiveTimings, formatTimingsReport } from './timings.ts';

const EFIVARS_DIR = '/sys/firmware/efi/efivars';

function efivarPath(name: string, guid: string): string {
  return `${EFIVARS_DIR}/${name}-${guid.toLowerCase()}`;
}

function bytesToBase64(bytes: Uint8Array): string {
  let binary = '';
  for (let i = 0; i < bytes.length; i++) {
    binary += String.fromCharCode(bytes[i]);
  }
  return btoa(binary);
}

function base64ToBytes(b64: string): Uint8Array {
  const binary = atob(b64.replace(/\s+/g, ''));
  const out = new Uint8Array(binary.length);
  for (let i = 0; i < binary.length; i++) {
    out[i] = binary.charCodeAt(i);
  }
  return out;
}

async function readEfivarPayload(
  cfg: LabConfig,
  name: string,
  guid: string,
  local = false,
): Promise<{ attributes: number; data: Uint8Array } | null> {
  const path = efivarPath(name, guid);
  const res = await runHostShell(
    cfg,
    `if [ -f "${path}" ]; then sudo base64 -w0 "${path}"; else printf "__MISSING__"; fi`,
    { local },
  );
  if (res.code !== 0) {
    throw new Error(`Failed to read ${path}: ${new TextDecoder().decode(res.stderr).trim()}`);
  }
  const text = new TextDecoder().decode(res.stdout).trim();
  if (text === '__MISSING__' || text.length === 0) return null;
  const raw = base64ToBytes(text);
  if (raw.length < 4) {
    throw new Error(`Efivar ${path} is shorter than 4-byte attribute header (${raw.length} bytes)`);
  }
  const attributes = new DataView(raw.buffer, raw.byteOffset, 4).getUint32(0, true);
  return { attributes, data: raw.slice(4) };
}

async function writeEfivarPayload(
  cfg: LabConfig,
  name: string,
  guid: string,
  attributes: number,
  payload: Uint8Array,
  local = false,
): Promise<void> {
  const path = efivarPath(name, guid);
  const full = new Uint8Array(4 + payload.length);
  new DataView(full.buffer).setUint32(0, attributes >>> 0, true);
  full.set(payload, 4);
  const b64 = bytesToBase64(full);
  const script = [
    'set -e',
    `if [ -f "${path}" ]; then sudo chattr -i "${path}" 2>/dev/null || true; fi`,
    `printf '%s' '${b64}' | base64 -d | sudo tee "${path}" >/dev/null`,
  ].join('\n');
  await runHostShellOrThrow(cfg, script, { local });
}

async function readBridgeState(cfg: LabConfig, local = false): Promise<BslStateEntry[]> {
  const raw = await readEfivarPayload(cfg, BSL_STATE_NAME, BSL_BRIDGE_GUID, local);
  if (!raw) {
    throw new Error(
      `${BSL_STATE_NAME}-${BSL_BRIDGE_GUID} is absent on host. Ensure BIOS with BiosStateLabBridgeDxe is flashed.`,
    );
  }
  return decodeBslState(raw.data);
}

async function readBridgeResult(cfg: LabConfig, local = false): Promise<BslResultDecoded | null> {
  const raw = await readEfivarPayload(cfg, BSL_RESULT_NAME, BSL_BRIDGE_GUID, local);
  if (!raw) return null;
  return decodeBslResult(raw.data);
}

function parseSelector(selector: string): { varStoreName: string; offset: number } | null {
  const match = /^([A-Za-z0-9_]+):(0x[0-9a-fA-F]+|\d+)$/.exec(selector.trim());
  if (!match) return null;
  const offset = match[2].startsWith('0x') || match[2].startsWith('0X')
    ? parseInt(match[2].slice(2), 16)
    : parseInt(match[2], 10);
  if (!Number.isInteger(offset) || offset < 0) return null;
  return { varStoreName: match[1], offset };
}

function parseNumberOrOption(rawValue: string, question: IfrQuestion | null): number {
  const trimmed = rawValue.trim();
  if (/^0x[0-9a-fA-F]+$/i.test(trimmed)) {
    return parseInt(trimmed.slice(2), 16);
  }
  if (/^\d+$/.test(trimmed)) {
    return parseInt(trimmed, 10);
  }
  if (question && question.options.length > 0) {
    const lower = trimmed.toLowerCase();
    const exact = question.options.find((o) => o.label.toLowerCase() === lower);
    if (exact) return exact.value;
    const partial = question.options.filter((o) => o.label.toLowerCase().includes(lower));
    if (partial.length === 1) return partial[0].value;
    if (partial.length > 1) {
      throw new Error(
        `Ambiguous option "${rawValue}" for ${question.prompt}: ${partial.map((o) => o.label).join(', ')}`,
      );
    }
  }
  throw new Error(`Cannot parse value "${rawValue}" as integer or known OneOf option`);
}

export function validateQuestionValue(question: IfrQuestion, value: number, unsafe: boolean): void {
  if (unsafe) return;
  if (question.options.length > 0) {
    if (!question.options.some((o) => o.value === value)) {
      const valid = question.options.map((o) => `${o.value}=${o.label}`).join(', ');
      throw new Error(`Value ${value} is not a valid option for "${question.prompt}" (${valid})`);
    }
  }
  if (question.min !== null && value < question.min) {
    throw new Error(`Value ${value} is below IFR minimum ${question.min} for "${question.prompt}"`);
  }
  if (question.max !== null && value > question.max) {
    throw new Error(`Value ${value} is above IFR maximum ${question.max} for "${question.prompt}"`);
  }
}

function formatHex(v: number, width = 1): string {
  return `0x${v.toString(16).padStart(width * 2, '0')}`;
}

function findQuestionsForQuery(
  registry: IfrRegistry,
  query: string,
  opts: { store?: string; form?: string } = {},
): IfrQuestion[] {
  const exactSel = parseSelector(query);
  const lower = query.toLowerCase();
  return registry.questions.filter((q) => {
    if (opts.store && q.varStoreName.toLowerCase() !== opts.store.toLowerCase()) return false;
    if (opts.form && q.formFile.toLowerCase() !== opts.form.toLowerCase()) return false;
    if (exactSel) {
      return q.varStoreName.toLowerCase() === exactSel.varStoreName.toLowerCase() && q.offset === exactSel.offset;
    }
    return (
      q.prompt.toLowerCase().includes(lower) ||
      q.help.toLowerCase().includes(lower) ||
      q.formTitle.toLowerCase().includes(lower) ||
      q.varStoreName.toLowerCase().includes(lower)
    );
  });
}

function renderQuestionLine(q: IfrQuestion, liveValue: number | null): string {
  const key = `${q.varStoreName}:0x${q.offset.toString(16)}`;
  const liveStr = liveValue !== null
    ? (() => {
      const opt = q.options.find((o) => o.value === liveValue);
      return opt
        ? `${liveValue} (${formatHex(liveValue, q.width)}) ["${opt.label}"]`
        : `${liveValue} (${formatHex(liveValue, q.width)})`;
    })()
    : '(n/a)';
  const lines = [
    `${key} (${q.width}B, ${q.type}) [${q.formFile} > ${q.formTitle}]`,
    `  Prompt:  ${q.prompt || '(unnamed)'}`,
  ];
  if (liveValue !== null) {
    lines.push(`  Current: ${liveStr}`);
  }
  if (q.options.length > 0) {
    const opts = q.options
      .map((o) => `${o.value}=${o.label}${o.isDefault ? '*' : ''}`)
      .join(', ');
    lines.push(`  Options: ${opts}`);
  } else if (q.min !== null || q.max !== null) {
    lines.push(
      `  Range:   min=${q.min ?? '?'} max=${q.max ?? '?'} step=${q.step ?? 1} default=${q.defaultValue ?? '?'}`,
    );
  }
  if (q.help) {
    lines.push(`  Help:    ${q.help.replace(/\s+/g, ' ').slice(0, 160)}`);
  }
  return lines.join('\n');
}

async function getHostBootId(cfg: LabConfig, local = false): Promise<string | null> {
  const res = await runHostShell(cfg, 'cat /proc/sys/kernel/random/boot_id', { local, timeoutSec: 5 });
  if (res.code !== 0) return null;
  return new TextDecoder().decode(res.stdout).trim() || null;
}

async function readLastPostCode(cfg: LabConfig): Promise<string | null> {
  try {
    const resp = await bmcFetch(cfg, '/post-codes', {}, 3000);
    if (!resp.ok) return null;
    const text = (await resp.text()).trim();
    const lines = text.split('\n').filter(Boolean);
    return lines.length > 0 ? lines[lines.length - 1] : null;
  } catch {
    return null;
  }
}

async function waitForHostReboot(
  cfg: LabConfig,
  previousBootId: string | null,
  timeoutSec: number,
  quiet = false,
): Promise<string> {
  const start = Date.now();
  const deadline = start + timeoutSec * 1000;
  let lastPost = '';
  let sawDown = false;

  while (Date.now() < deadline) {
    await new Promise((r) => setTimeout(r, 3000));
    const elapsed = Math.round((Date.now() - start) / 1000);

    const post = await readLastPostCode(cfg);
    if (post && post !== lastPost) {
      lastPost = post;
      if (!quiet) console.error(`[+${elapsed}s] POST: ${post}`);
    }

    const bootId = await getHostBootId(cfg, false);
    if (!bootId) {
      if (!sawDown) {
        sawDown = true;
        if (!quiet) console.error(`[+${elapsed}s] Host offline (rebooting)...`);
      }
      continue;
    }
    if (!previousBootId || bootId !== previousBootId) {
      if (!quiet) console.error(`[+${elapsed}s] Host online with new boot_id=${bootId}`);
      return bootId;
    }
  }
  throw new Error(`Timed out after ${timeoutSec}s waiting for host to reboot (last POST: ${lastPost || 'n/a'})`);
}

function usage(): string {
  return [
    'Usage: deno task lab:bios <command> [args] [options]',
    '',
    'Commands:',
    '  search <query>                  Search IFR parameters by prompt, help, form, or VarStore:0xOffset',
    '  state                           Show live BiosStateLabState varstores and last result',
    '  result                          Show decoded BiosStateLabResult from last queued request',
    '  get <selector|query>            Read live decoded value(s) for VarStore:0xOffset or prompt query',
    '  set <VarStore:0xOff>=<val> ...  Queue BIOS setting change(s) via BiosStateLabRequest',
    '  reset                           Trigger pre-memory IPMI clear-cmos BIOS reset (restores patched defaults)',
    '',
    'Common options:',
    '  --config <path>       Path to local lab-hosts YAML file',
    '  --profile <name>      Load docs/lab-hosts.local-<name>.yaml',
    '  --local               Access local /sys/firmware/efi/efivars instead of SSH',
    '  --store <name>        Filter search by varstore name (e.g. SocketMemoryConfig)',
    '  --form <name>         Filter search by form file (e.g. SocketSetup)',
    '  --rebuild-ifr         Force re-extraction of IFR JSON cache from base ROM',
    '  --limit <n>           Max results for search/get (default: 30)',
    '  --json                Emit JSON output',
    '',
    'Set options:',
    '  --auto-reset          Set AUTO_RESET flag (cold reset in DXE after apply; default: true)',
    '  --warm-reset          Set AUTO_WARM_RESET flag instead of cold reset',
    '  --no-auto-reset       Do not trigger DXE reset (apply only; takes effect on next reboot)',
    '  --width <1|2|4>       Explicit byte width when writing an unmapped raw offset with --unsafe',
    '  --unsafe              Skip IFR option/min/max validation or allow raw offsets',
    '  --dry-run             Validate and display planned writes without modifying efivars',
    '  --reboot              Reboot host immediately after queuing request',
    '  --ipmi-reset          Use IPMI chassis power reset instead of OS reboot',
    '  --wait                Wait for host reboot completion, verify BiosStateLabResult & new state',
    '  --timeout <sec>       Reboot wait timeout in seconds (default: 420)',
    '  --timings             Also read live IMC memory timings after --wait completes',
    '  -h, --help            Show this help',
  ].join('\n');
}

async function main(): Promise<void> {
  const args = parseArgs(Deno.args, {
    string: ['config', 'profile', 'store', 'form', 'limit', 'width', 'timeout'],
    boolean: [
      'local',
      'rebuild-ifr',
      'json',
      'auto-reset',
      'warm-reset',
      'unsafe',
      'dry-run',
      'reboot',
      'ipmi-reset',
      'wait',
      'timings',
      'help',
    ],
    negatable: ['auto-reset'],
    default: { 'auto-reset': true },
    alias: { h: 'help' },
  });

  if (args.help || args._.length === 0) {
    console.log(usage());
    Deno.exit(args.help ? 0 : 2);
  }

  const command = String(args._[0]);
  const limit = args.limit ? Number(args.limit) : 30;
  const local = Boolean(args.local);

  if (command === 'search') {
    const query = args._.slice(1).join(' ').trim();
    if (!query) throw new Error('search requires a query string');
    const registry = await loadOrBuildIfrRegistry({ rebuild: args['rebuild-ifr'] });
    const matches = findQuestionsForQuery(registry, query, { store: args.store, form: args.form });
    const sliced = matches.slice(0, limit);
    if (args.json) {
      console.log(JSON.stringify({ total: matches.length, matches: sliced }, null, 2));
      return;
    }
    console.log(
      `Found ${matches.length} IFR question(s)${matches.length > sliced.length ? ` (showing ${sliced.length})` : ''}:`,
    );
    for (const q of sliced) {
      console.log(renderQuestionLine(q, null));
    }
    return;
  }

  const cfg: LabConfig = local ? {} : await loadLabConfig(args.config, args.profile);

  if (command === 'state') {
    const entries = await readBridgeState(cfg, local);
    const result = await readBridgeResult(cfg, local);
    if (args.json) {
      console.log(
        JSON.stringify(
          {
            varstores: entries.map((e) => ({
              name: e.name,
              guid: e.guid,
              attributes: e.attributes,
              status: `0x${e.status.toString(16)}`,
              size: e.data.length,
            })),
            lastResult: result
              ? {
                version: result.version,
                flags: result.flags,
                didReset: result.didReset,
                overallStatus: `0x${result.overallStatus.toString(16)}`,
                entries: result.entries.map((r) => ({
                  requestIndex: r.requestIndex,
                  status: `0x${r.status.toString(16)}`,
                })),
              }
              : null,
          },
          null,
          2,
        ),
      );
      return;
    }
    console.log(`BiosStateLabState (${entries.length} varstores):`);
    for (const e of entries) {
      console.log(
        `  ${e.name.padEnd(28)} guid=${e.guid}  size=${String(e.data.length).padStart(5)}B  attrs=0x${
          e.attributes.toString(16)
        }  status=0x${e.status.toString(16)}`,
      );
    }
    if (result) {
      console.log(
        `Last BiosStateLabResult: overall=0x${
          result.overallStatus.toString(16)
        } didReset=${result.didReset} entries=${result.entries.length}`,
      );
    }
    return;
  }

  if (command === 'result') {
    const result = await readBridgeResult(cfg, local);
    if (!result) {
      if (args.json) console.log('null');
      else console.log('BiosStateLabResult is absent (no queued request has been processed yet).');
      return;
    }
    const serialized = {
      version: result.version,
      flags: result.flags,
      didReset: result.didReset,
      overallStatus: `0x${result.overallStatus.toString(16)}`,
      entries: result.entries.map((e) => ({
        requestIndex: e.requestIndex,
        status: `0x${e.status.toString(16)}`,
      })),
    };
    if (args.json) {
      console.log(JSON.stringify(serialized, null, 2));
    } else {
      console.log(
        `BiosStateLabResult: overall=0x${
          result.overallStatus.toString(16)
        } didReset=${result.didReset} (${result.entries.length} entries)`,
      );
      for (const e of result.entries) {
        console.log(`  [${e.requestIndex}] status=0x${e.status.toString(16)}`);
      }
    }
    return;
  }

  if (command === 'get') {
    const query = args._.slice(1).join(' ').trim();
    if (!query) throw new Error('get requires a VarStore:0xOffset selector or search query');
    const [registry, stateEntries] = await Promise.all([
      loadOrBuildIfrRegistry({ rebuild: args['rebuild-ifr'] }),
      readBridgeState(cfg, local),
    ]);
    const stateByKey = new Map<string, BslStateEntry>();
    for (const e of stateEntries) {
      if (e.status === 0n) stateByKey.set(`${e.name.toLowerCase()}:${e.guid.toLowerCase()}`, e);
    }

    const matches = findQuestionsForQuery(registry, query, { store: args.store, form: args.form });
    const exactSel = parseSelector(query);

    if (matches.length === 0 && exactSel) {
      // Raw byte read fallback for unmapped offsets
      const entry = stateEntries.find((e) =>
        e.name.toLowerCase() === exactSel.varStoreName.toLowerCase() && e.status === 0n
      );
      if (!entry) throw new Error(`VarStore ${exactSel.varStoreName} not found in BiosStateLabState`);
      const width = args.width ? Number(args.width) : 1;
      if (exactSel.offset + width > entry.data.length) {
        throw new Error(
          `Offset 0x${exactSel.offset.toString(16)} (+${width}) exceeds ${entry.name} size (${entry.data.length})`,
        );
      }
      const val = readUintLE(entry.data, exactSel.offset, width);
      if (args.json) {
        console.log(
          JSON.stringify(
            { varStore: entry.name, guid: entry.guid, offset: exactSel.offset, width, value: val },
            null,
            2,
          ),
        );
      } else {
        console.log(
          `${entry.name}:0x${exactSel.offset.toString(16)} (${width}B raw) = ${val} (${formatHex(val, width)})`,
        );
      }
      return;
    }

    const sliced = matches.slice(0, limit);
    const enriched = sliced.map((q) => {
      const entry = stateByKey.get(`${q.varStoreName.toLowerCase()}:${q.varStoreGuid.toLowerCase()}`);
      const liveValue = entry && q.offset + q.width <= entry.data.length
        ? readUintLE(entry.data, q.offset, q.width)
        : null;
      const selectedOption = liveValue !== null ? (q.options.find((o) => o.value === liveValue) ?? null) : null;
      return { question: q, liveValue, selectedOption };
    });

    if (args.json) {
      console.log(JSON.stringify({ total: matches.length, items: enriched }, null, 2));
      return;
    }
    if (enriched.length === 0) {
      console.log(`No matching IFR questions for "${query}".`);
      return;
    }
    for (const item of enriched) {
      console.log(renderQuestionLine(item.question, item.liveValue));
    }
    return;
  }

  if (command === 'set') {
    const assignments = args._.slice(1).map(String);
    if (assignments.length === 0) {
      throw new Error('set requires at least one <VarStore:0xOffset>=<value> assignment');
    }
    const [registry, stateEntries] = await Promise.all([
      loadOrBuildIfrRegistry({ rebuild: args['rebuild-ifr'] }),
      readBridgeState(cfg, local),
    ]);

    const writes: BslRequestWrite[] = [];
    const summary: Array<{
      key: string;
      prompt: string;
      width: number;
      oldValue: number;
      newValue: number;
      optionLabel: string | null;
    }> = [];

    for (const rawAssign of assignments) {
      const eq = rawAssign.indexOf('=');
      if (eq < 1) throw new Error(`Invalid assignment "${rawAssign}" (expected VarStore:0xOffset=value)`);
      const lhs = rawAssign.slice(0, eq).trim();
      const rhs = rawAssign.slice(eq + 1).trim();
      const sel = parseSelector(lhs);
      if (!sel) throw new Error(`Invalid selector "${lhs}" (expected VarStore:0xOffset)`);

      const matchingQuestions = findQuestionsForQuery(registry, lhs);
      const question = matchingQuestions[0] ?? null;
      const stateEntry = stateEntries.find(
        (e) =>
          e.status === 0n &&
          e.name.toLowerCase() === sel.varStoreName.toLowerCase() &&
          (!question || e.guid.toLowerCase() === question.varStoreGuid.toLowerCase()),
      );
      if (!stateEntry) {
        throw new Error(`VarStore "${sel.varStoreName}" is not managed by BiosStateLabBridge`);
      }

      if (!question && !args.unsafe) {
        throw new Error(
          `No IFR question found at ${lhs}. Use "lab:bios search" to verify the offset, or pass --unsafe --width <1|2|4>.`,
        );
      }

      const width = args.width ? Number(args.width) : (question ? question.width : 1);
      if (![1, 2, 4].includes(width)) {
        throw new Error(`Unsupported field width ${width} (expected 1, 2, or 4)`);
      }
      if (sel.offset + width > stateEntry.data.length) {
        throw new Error(
          `Offset 0x${
            sel.offset.toString(16)
          } (+${width}B) exceeds ${stateEntry.name} size (${stateEntry.data.length}B)`,
        );
      }

      const newValue = parseNumberOrOption(rhs, question);
      if (question) {
        validateQuestionValue(question, newValue, Boolean(args.unsafe));
      }
      const oldValue = readUintLE(stateEntry.data, sel.offset, width);
      const data = encodeUintLE(newValue, width);

      writes.push({
        name: stateEntry.name,
        guid: stateEntry.guid,
        offset: sel.offset,
        data,
      });
      summary.push({
        key: `${stateEntry.name}:0x${sel.offset.toString(16)}`,
        prompt: question?.prompt || '(raw offset)',
        width,
        oldValue,
        newValue,
        optionLabel: question?.options.find((o) => o.value === newValue)?.label ?? null,
      });
    }

    let flags = 0;
    if (args['warm-reset']) flags = BSL_REQUEST_FLAG_AUTO_WARM_RESET;
    else if (args['auto-reset']) flags = BSL_REQUEST_FLAG_AUTO_RESET;

    const reqPayload = encodeBslRequest(writes, flags);

    if (args['dry-run']) {
      if (args.json) {
        console.log(
          JSON.stringify({ dryRun: true, flags, requestBytes: reqPayload.length, changes: summary }, null, 2),
        );
      } else {
        console.log(`Dry run (${reqPayload.length}B BSLREQ01, flags=0x${flags.toString(16)}):`);
        for (const s of summary) {
          console.log(
            `  ${s.key} (${s.prompt}): ${s.oldValue} -> ${s.newValue}${s.optionLabel ? ` ["${s.optionLabel}"]` : ''}`,
          );
        }
      }
      return;
    }

    const prevBootId = args.reboot && args.wait ? await getHostBootId(cfg, local) : null;
    await writeEfivarPayload(cfg, BSL_REQUEST_NAME, BSL_BRIDGE_GUID, 0x00000007, reqPayload, local);

    if (!args.reboot) {
      if (args.json) {
        console.log(
          JSON.stringify({ queued: true, flags, requestBytes: reqPayload.length, changes: summary }, null, 2),
        );
      } else {
        console.log(`Queued ${BSL_REQUEST_NAME} (${reqPayload.length}B, flags=0x${flags.toString(16)}):`);
        for (const s of summary) {
          console.log(
            `  ${s.key} (${s.prompt}): ${s.oldValue} -> ${s.newValue}${s.optionLabel ? ` ["${s.optionLabel}"]` : ''}`,
          );
        }
        console.log('Reboot the host to apply (or pass --reboot --wait).');
      }
      return;
    }

    if (args['ipmi-reset']) {
      await runIpmi(cfg, ['chassis', 'power', 'reset']);
    } else {
      await runHostShell(cfg, 'sudo nohup sh -c "sleep 1; reboot" >/dev/null 2>&1 &', { local });
    }

    if (!args.wait) {
      if (args.json) {
        console.log(JSON.stringify({ queued: true, rebooted: true, flags, changes: summary }, null, 2));
      } else {
        console.log(`Queued ${summary.length} change(s) and initiated host reboot.`);
      }
      return;
    }

    const timeoutSec = args.timeout ? Number(args.timeout) : 420;
    const newBootId = await waitForHostReboot(cfg, prevBootId, timeoutSec, Boolean(args.json));

    const [postResult, postState] = await Promise.all([
      readBridgeResult(cfg, local),
      readBridgeState(cfg, local),
    ]);

    const verified = summary.map((s, idx) => {
      const w = writes[idx];
      const entry = postState.find(
        (e) => e.status === 0n && e.name === w.name && e.guid.toLowerCase() === w.guid.toLowerCase(),
      );
      const actualValue = entry ? readUintLE(entry.data, w.offset, s.width) : null;
      return { ...s, actualValue, matched: actualValue === s.newValue };
    });

    const timings = args.timings ? await collectLiveTimings(cfg, { local }) : null;

    if (args.json) {
      console.log(
        JSON.stringify(
          {
            bootId: newBootId,
            result: postResult
              ? {
                didReset: postResult.didReset,
                overallStatus: `0x${postResult.overallStatus.toString(16)}`,
                entries: postResult.entries.map((e) => ({
                  requestIndex: e.requestIndex,
                  status: `0x${e.status.toString(16)}`,
                })),
              }
              : null,
            verified,
            timings,
          },
          null,
          2,
        ),
      );
    } else {
      console.log(
        `Applied after reboot (boot_id=${newBootId}): overall=${
          postResult ? `0x${postResult.overallStatus.toString(16)}` : 'missing'
        } didReset=${postResult?.didReset ?? false}`,
      );
      for (const v of verified) {
        console.log(
          `  ${v.key} (${v.prompt}): ${v.oldValue} -> ${v.actualValue} (expected ${v.newValue}) ${
            v.matched ? 'OK' : 'MISMATCH'
          }`,
        );
      }
      if (timings) {
        console.log('\n' + formatTimingsReport(timings));
      }
    }

    if (verified.some((v) => !v.matched) || (postResult && postResult.overallStatus !== 0n)) {
      Deno.exit(1);
    }
    return;
  }

  if (command === 'reset') {
    const prevBootId = args.wait ? await getHostBootId(cfg, local) : null;
    // IPMI 2.0 Set System Boot Options, Param 5 (Boot Flags):
    // Data1=0x80 (Boot Flags Valid), Data2=0x80 (CMOS Clear), Data3..5=0x00.
    // Note: `ipmitool chassis bootparam set ... options=clear-cmos` is rejected by ipmitool;
    // sending the raw IPMI command sets the exact standard CMOS Clear bit directly.
    await runIpmi(cfg, ['raw', '0x00', '0x08', '0x05', '0x80', '0x80', '0x00', '0x00', '0x00']);
    if (!args.json) {
      console.error('[bmc] Set IPMI chassis bootflag CMOS Clear (Param 5 = 0x80 0x80 0x00 0x00 0x00).');
    }
    if (args.reboot || args['ipmi-reset'] || args.wait) {
      if (args['ipmi-reset'] || !prevBootId) {
        await runIpmi(cfg, ['chassis', 'power', 'cycle']).catch(() => runIpmi(cfg, ['chassis', 'power', 'reset']));
      } else {
        await runHostShell(cfg, 'sudo nohup sh -c "sleep 1; reboot" >/dev/null 2>&1 &', { local });
      }
    }
    if (!args.wait) {
      if (args.json) {
        console.log(
          JSON.stringify({ clearCmosSet: true, rebooted: Boolean(args.reboot || args['ipmi-reset']) }, null, 2),
        );
      } else {console.log(
          'IPMI clear-cmos flag armed (BiosStateRollbackPei will restore BslFactoryDefaults on next boot).',
        );}
      return;
    }
    const timeoutSec = args.timeout ? Number(args.timeout) : 420;
    const newBootId = await waitForHostReboot(cfg, prevBootId, timeoutSec, Boolean(args.json));
    const timings = args.timings ? await collectLiveTimings(cfg, { local }) : null;
    if (args.json) {
      console.log(JSON.stringify({ clearCmosSet: true, bootId: newBootId, timings }, null, 2));
    } else {
      console.log(`BIOS reset complete (boot_id=${newBootId}).`);
      if (timings) console.log('\n' + formatTimingsReport(timings));
    }
    return;
  }

  throw new Error(`Unknown command: ${command}\n\n${usage()}`);
}

if (import.meta.main) {
  try {
    await main();
  } catch (error) {
    console.error(error instanceof Error ? error.message : String(error));
    Deno.exit(1);
  }
}
