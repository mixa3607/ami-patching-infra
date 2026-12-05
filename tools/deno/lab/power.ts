import { parseArgs } from '@std/cli/parse-args';
import { dirname, fromFileUrl, join, resolve } from '@std/path';
import { parse as parseYaml } from '@std/yaml';
import { z } from 'zod';

const powerPlugSchema = z.object({
  configured: z.boolean(),
  provider: z.literal('homeassistant'),
  api_url: z.string().url(),
  entity_id: z.string().regex(/^[a-z0-9_]+\.[a-z0-9_]+$/),
  power_sensor_entity_id: z.string().regex(/^[a-z0-9_]+\.[a-z0-9_]+$/).nullable().optional(),
  token: z.string().min(1),
});

const labHostsSchema = z.object({
  recovery: z.object({
    power_plug: powerPlugSchema,
  }),
});

const haStateSchema = z.object({
  entity_id: z.string(),
  state: z.string(),
  last_changed: z.string().optional(),
  attributes: z.record(z.string(), z.unknown()).optional(),
});

type PowerPlugConfig = z.infer<typeof powerPlugSchema>;
type HaState = z.infer<typeof haStateSchema>;

interface PlugStatus {
  entity_id: string;
  state: string;
  last_changed: string | null;
  power_watts: number | null;
}

const REQUEST_TIMEOUT_MS = 10_000;
const STATE_POLL_TIMEOUT_MS = 15_000;
const STATE_POLL_INTERVAL_MS = 500;

function repoRoot(): string {
  return resolve(dirname(fromFileUrl(import.meta.url)), '../../..');
}

async function resolveConfigPath(explicitPath?: string, profile?: string): Promise<string> {
  if (explicitPath) return resolve(explicitPath);
  const docsDir = join(repoRoot(), 'docs');
  if (profile) {
    return join(docsDir, `lab-hosts.local-${profile}.yaml`);
  }
  const matches: string[] = [];
  for await (const entry of Deno.readDir(docsDir)) {
    if (entry.isFile && /^lab-hosts\.local(?:-[^.]+)?\.yaml$/.test(entry.name)) {
      matches.push(join(docsDir, entry.name));
    }
  }
  matches.sort();
  if (matches.length === 1) return matches[0];
  if (matches.length === 0) {
    throw new Error(
      `No local lab config found in ${docsDir}. Copy docs/lab-hosts.example.yaml to docs/lab-hosts.local-<family>.yaml.`,
    );
  }
  throw new Error(
    `Multiple local lab configs found (${
      matches.map((p) => p.split('/').pop()).join(', ')
    }). Pass --profile <name> or --config <path>.`,
  );
}

async function loadPlugConfig(configPath: string): Promise<PowerPlugConfig> {
  const raw = await Deno.readTextFile(configPath);
  const parsed = labHostsSchema.parse(parseYaml(raw));
  const plug = parsed.recovery.power_plug;
  if (!plug.configured) {
    throw new Error(`recovery.power_plug.configured is false in ${configPath}`);
  }
  return plug;
}

function haUrl(baseUrl: string, path: string): string {
  return `${baseUrl.replace(/\/+$/, '')}${path}`;
}

async function haFetchJson(
  plug: PowerPlugConfig,
  method: 'GET' | 'POST',
  path: string,
  body?: unknown,
): Promise<unknown> {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), REQUEST_TIMEOUT_MS);
  try {
    const headers: Record<string, string> = {
      Authorization: `Bearer ${plug.token}`,
    };
    if (body !== undefined) {
      headers['Content-Type'] = 'application/json';
    }
    const response = await fetch(haUrl(plug.api_url, path), {
      method,
      headers,
      body: body !== undefined ? JSON.stringify(body) : undefined,
      signal: controller.signal,
    });
    if (!response.ok) {
      const detail = (await response.text()).slice(0, 200).trim();
      throw new Error(
        `Home Assistant ${method} ${path} failed with HTTP ${response.status}${detail ? `: ${detail}` : ''}`,
      );
    }
    return await response.json();
  } finally {
    clearTimeout(timer);
  }
}

async function readState(plug: PowerPlugConfig, entityId: string): Promise<HaState> {
  const json = await haFetchJson(plug, 'GET', `/api/states/${encodeURIComponent(entityId)}`);
  return haStateSchema.parse(json);
}

async function readPlugStatus(plug: PowerPlugConfig): Promise<PlugStatus> {
  const sw = await readState(plug, plug.entity_id);
  let powerWatts: number | null = null;
  if (plug.power_sensor_entity_id) {
    const sensor = await readState(plug, plug.power_sensor_entity_id);
    const parsed = Number(sensor.state);
    if (Number.isFinite(parsed)) {
      powerWatts = parsed;
    }
  }
  return {
    entity_id: sw.entity_id,
    state: sw.state,
    last_changed: sw.last_changed ?? null,
    power_watts: powerWatts,
  };
}

async function setSwitchState(plug: PowerPlugConfig, target: 'on' | 'off'): Promise<PlugStatus> {
  const domain = plug.entity_id.split('.')[0];
  const service = target === 'on' ? 'turn_on' : 'turn_off';
  await haFetchJson(plug, 'POST', `/api/services/${encodeURIComponent(domain)}/${service}`, {
    entity_id: plug.entity_id,
  });
  const deadline = Date.now() + STATE_POLL_TIMEOUT_MS;
  while (Date.now() < deadline) {
    const status = await readPlugStatus(plug);
    if (status.state === target) {
      return status;
    }
    await new Promise((r) => setTimeout(r, STATE_POLL_INTERVAL_MS));
  }
  const latest = await readPlugStatus(plug);
  throw new Error(`Timed out waiting for ${plug.entity_id} to become '${target}' (current state: '${latest.state}')`);
}

function formatStatus(status: PlugStatus, asJson: boolean): string {
  if (asJson) return JSON.stringify(status, null, 2);
  const watts = status.power_watts !== null ? ` (${status.power_watts} W)` : '';
  const changed = status.last_changed ? ` changed=${status.last_changed}` : '';
  return `${status.entity_id}: ${status.state}${watts}${changed}`;
}

function usage(): string {
  return [
    'Usage: deno task lab:power <status|on|off|cycle> [options]',
    '',
    'Options:',
    '  --config <path>       Path to local lab-hosts YAML file',
    '  --profile <name>      Load docs/lab-hosts.local-<name>.yaml',
    '  --off-seconds <sec>   Wait duration while off during cycle (default: 10)',
    '  --json                Emit status as JSON',
    '  -h, --help            Show this help',
  ].join('\n');
}

async function main(): Promise<void> {
  const args = parseArgs(Deno.args, {
    string: ['config', 'profile', 'off-seconds'],
    boolean: ['json', 'help'],
    alias: { h: 'help' },
  });

  if (args.help || args._.length === 0) {
    console.log(usage());
    Deno.exit(args.help ? 0 : 2);
  }

  const command = String(args._[0]);
  if (!['status', 'on', 'off', 'cycle'].includes(command)) {
    console.error(`Unknown command: ${command}\n\n${usage()}`);
    Deno.exit(2);
  }

  const configPath = await resolveConfigPath(args.config, args.profile);
  const plug = await loadPlugConfig(configPath);

  if (command === 'status') {
    const status = await readPlugStatus(plug);
    console.log(formatStatus(status, args.json));
    return;
  }

  if (command === 'on' || command === 'off') {
    const status = await setSwitchState(plug, command);
    console.log(formatStatus(status, args.json));
    return;
  }

  const offSeconds = args['off-seconds'] !== undefined ? Number(args['off-seconds']) : 10;
  if (!Number.isFinite(offSeconds) || offSeconds < 1 || offSeconds > 300) {
    throw new Error(`Invalid --off-seconds value: ${args['off-seconds']} (expected 1..300)`);
  }
  await setSwitchState(plug, 'off');
  await new Promise((r) => setTimeout(r, Math.round(offSeconds * 1000)));
  const finalStatus = await setSwitchState(plug, 'on');
  console.log(formatStatus(finalStatus, args.json));
}

if (import.meta.main) {
  try {
    await main();
  } catch (error) {
    console.error(error instanceof Error ? error.message : String(error));
    Deno.exit(1);
  }
}
