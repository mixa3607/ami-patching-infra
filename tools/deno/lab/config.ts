import { dirname, fromFileUrl, join, resolve } from '@std/path';
import { parse as parseYaml } from '@std/yaml';
import { z } from 'zod';

const configuredPowerPlugSchema = z.object({
  configured: z.literal(true),
  provider: z.literal('homeassistant'),
  api_url: z.string().url(),
  entity_id: z.string().regex(/^[a-z0-9_]+\.[a-z0-9_]+$/),
  power_sensor_entity_id: z.string().regex(/^[a-z0-9_]+\.[a-z0-9_]+$/).nullable().optional(),
  token: z.string().min(1),
});

const unconfiguredPowerPlugSchema = z.object({
  configured: z.literal(false),
  provider: z.string().nullable().optional(),
  api_url: z.string().nullable().optional(),
  entity_id: z.string().nullable().optional(),
  power_sensor_entity_id: z.string().nullable().optional(),
  token: z.string().nullable().optional(),
});

export const powerPlugSchema = z.discriminatedUnion('configured', [
  configuredPowerPlugSchema,
  unconfiguredPowerPlugSchema,
]);

export const ipmiSchema = z.object({
  interface: z.string().default('lanplus'),
  lan_channel: z.number().int().optional(),
  user: z.string().min(1),
  pass: z.string().min(1),
});

export const httpAuthSchema = z.object({
  url: z.string().url(),
  user: z.string().min(1),
  pass: z.string().min(1),
});

export const sshSchema = z.object({
  port: z.number().int().default(22),
  auth: z.string().optional(),
  user: z.string().min(1),
  pass: z.string().optional(),
  sudo: z.string().optional(),
  options: z.array(z.string()).default([]),
});

export const labConfigSchema = z.object({
  board: z.object({
    bios_family: z.string().optional(),
    bmc_family: z.string().optional(),
    bmc_lan: z.string().optional(),
    cpu_stepping: z.string().optional(),
  }).optional(),
  bmc: z.object({
    fqdn: z.string().optional(),
    ip: z.string().min(1),
    mac: z.string().optional(),
    ipmi: ipmiSchema.optional(),
    ssh: sshSchema.optional(),
    web: httpAuthSchema.optional(),
    novnc: httpAuthSchema.optional(),
  }).optional(),
  host: z.object({
    fqdn: z.string().optional(),
    ip: z.string().min(1),
    mac: z.string().optional(),
    access: z.string().optional(),
    ssh: sshSchema,
    flash: z.object({
      bios_method: z.string().optional(),
      bmc_method: z.string().optional(),
      bmc_flash_dir: z.string().optional(),
      bmc_flash_bin: z.string().optional(),
      efi_mount: z.string().optional(),
    }).optional(),
  }).optional(),
  recovery: z.object({
    power_plug: powerPlugSchema.optional(),
  }).optional(),
});

export type PowerPlugConfig = z.infer<typeof configuredPowerPlugSchema>;
export type LabConfig = z.infer<typeof labConfigSchema>;

export function repoRoot(): string {
  return resolve(dirname(fromFileUrl(import.meta.url)), '../../..');
}

export async function resolveConfigPath(explicitPath?: string, profile?: string): Promise<string> {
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

export async function loadLabConfig(explicitPath?: string, profile?: string): Promise<LabConfig> {
  const configPath = await resolveConfigPath(explicitPath, profile);
  const raw = await Deno.readTextFile(configPath);
  return labConfigSchema.parse(parseYaml(raw));
}

export interface CommandResult {
  code: number;
  stdout: Uint8Array;
  stderr: Uint8Array;
}

export async function runHostShell(
  cfg: LabConfig,
  shellScript: string,
  opts: { local?: boolean; stdin?: Uint8Array; timeoutSec?: number } = {},
): Promise<CommandResult> {
  const timeoutSec = opts.timeoutSec ?? 15;
  let cmd: string;
  let args: string[];

  if (opts.local) {
    cmd = 'sh';
    args = ['-c', shellScript];
  } else {
    if (!cfg.host) {
      throw new Error('Lab config is missing host section');
    }
    const ssh = cfg.host.ssh;
    cmd = 'ssh';
    args = [
      '-o',
      'BatchMode=yes',
      '-o',
      `ConnectTimeout=${timeoutSec}`,
      '-o',
      'StrictHostKeyChecking=accept-new',
      '-p',
      String(ssh.port),
      ...ssh.options,
      `${ssh.user}@${cfg.host.ip}`,
      shellScript,
    ];
  }

  const command = new Deno.Command(cmd, {
    args,
    stdin: opts.stdin ? 'piped' : 'null',
    stdout: 'piped',
    stderr: 'piped',
  });

  const child = command.spawn();
  if (opts.stdin) {
    const writer = child.stdin.getWriter();
    await writer.write(opts.stdin);
    await writer.close();
  }
  const output = await child.output();
  return {
    code: output.code,
    stdout: output.stdout,
    stderr: output.stderr,
  };
}

export async function runHostShellOrThrow(
  cfg: LabConfig,
  shellScript: string,
  opts: { local?: boolean; stdin?: Uint8Array; timeoutSec?: number } = {},
): Promise<string> {
  const res = await runHostShell(cfg, shellScript, opts);
  const stderrText = new TextDecoder().decode(res.stderr).trim();
  if (res.code !== 0) {
    throw new Error(`Host command failed (exit ${res.code})${stderrText ? `: ${stderrText}` : ''}`);
  }
  return new TextDecoder().decode(res.stdout);
}

export async function runIpmi(cfg: LabConfig, ipmiArgs: string[]): Promise<string> {
  if (!cfg.bmc?.ipmi) {
    throw new Error('Lab config is missing bmc.ipmi section');
  }
  const ipmi = cfg.bmc.ipmi;
  const cmd = new Deno.Command('ipmitool', {
    args: [
      '-I',
      ipmi.interface,
      '-H',
      cfg.bmc.ip,
      '-U',
      ipmi.user,
      '-P',
      ipmi.pass,
      ...ipmiArgs,
    ],
    stdout: 'piped',
    stderr: 'piped',
  });
  const output = await cmd.output();
  const stdout = new TextDecoder().decode(output.stdout);
  const stderr = new TextDecoder().decode(output.stderr).trim();
  if (output.code !== 0) {
    throw new Error(`ipmitool ${ipmiArgs.join(' ')} failed (exit ${output.code})${stderr ? `: ${stderr}` : ''}`);
  }
  return stdout;
}

export async function bmcFetch(
  cfg: LabConfig,
  path: string,
  init: RequestInit = {},
  timeoutMs = 15_000,
): Promise<Response> {
  if (!cfg.bmc?.novnc) {
    throw new Error('Lab config is missing bmc.novnc section');
  }
  const baseUrl = cfg.bmc.novnc.url.replace(/\/+$/, '');
  const auth = btoa(`${cfg.bmc.novnc.user}:${cfg.bmc.novnc.pass}`);
  const headers = new Headers(init.headers);
  headers.set('Authorization', `Basic ${auth}`);

  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), timeoutMs);
  try {
    return await fetch(`${baseUrl}${path.startsWith('/') ? path : `/${path}`}`, {
      ...init,
      headers,
      signal: controller.signal,
    });
  } finally {
    clearTimeout(timer);
  }
}
