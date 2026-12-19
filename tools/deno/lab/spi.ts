import { parseArgs } from '@std/cli/parse-args';
import { resolve } from '@std/path';
import { type LabConfig, loadLabConfig, type PowerPlugConfig, runSshShell, type SpiFlasherConfig } from './config.ts';
import { readPlugStatus, setSwitchState } from './power.ts';

export const EXPECTED_ROM_SIZE = 32 * 1024 * 1024; // 32 MiB W25Q256JVFQ
export const FLASH_DESCRIPTOR_MAGIC = 0x0ff0a55a;
const MAX_SAFE_OFF_WATTS = 1.0;

function shellQuote(arg: string): string {
  return `'${arg.replaceAll("'", "'\\''")}'`;
}

async function sha256Hex(bytes: Uint8Array): Promise<string> {
  const copy = new Uint8Array(bytes.byteLength);
  copy.set(bytes);
  const digest = await crypto.subtle.digest('SHA-256', copy.buffer);
  return Array.from(new Uint8Array(digest), (b) => b.toString(16).padStart(2, '0')).join('');
}

export function validateSpiRomImage(rom: Uint8Array, path: string, allowUnverified = false): void {
  if (rom.length !== EXPECTED_ROM_SIZE) {
    throw new Error(`Invalid ROM size for ${path}: expected ${EXPECTED_ROM_SIZE} bytes (32 MiB), got ${rom.length}`);
  }
  if (allowUnverified) return;

  const view = new DataView(rom.buffer, rom.byteOffset, rom.byteLength);
  const magic = view.getUint32(0x10, true);
  if (magic !== FLASH_DESCRIPTOR_MAGIC) {
    throw new Error(
      `Invalid Intel Flash Descriptor signature at 0x10 in ${path}: expected 0x${
        FLASH_DESCRIPTOR_MAGIC.toString(16)
      }, got 0x${magic.toString(16)}`,
    );
  }
  const fitPtr = view.getUint32(0x01ffffc0, true);
  const fitOff = (fitPtr - 0xfe000000) >>> 0;
  const fitSig = fitOff + 8 <= rom.length ? new TextDecoder().decode(rom.subarray(fitOff, fitOff + 8)) : '';
  if (fitSig !== '_FIT_   ') {
    throw new Error(
      `Refusing to flash ${path}: FIT pointer at 0x01FFFFC0 (0x${fitPtr.toString(16)} -> SPI 0x${
        fitOff.toString(16)
      }) does not point to "_FIT_   " (pass --allow-unverified-rom to override)`,
    );
  }
}

function requireSpiFlasher(cfg: LabConfig): SpiFlasherConfig {
  const flasher = cfg.recovery?.spi_flasher;
  if (!flasher || !flasher.configured) {
    throw new Error('recovery.spi_flasher is not configured in the selected lab config');
  }
  return flasher;
}

function requirePowerPlug(cfg: LabConfig): PowerPlugConfig {
  const plug = cfg.recovery?.power_plug;
  if (!plug || !plug.configured) {
    throw new Error(
      'recovery.power_plug is not configured; cannot guarantee AC-OFF before closing SPI relays (pass --skip-power-off only if AC is physically unplugged)',
    );
  }
  return plug;
}

async function isHostReachableByPing(ip: string): Promise<boolean> {
  const out = await new Deno.Command('ping', {
    args: ['-c', '1', '-W', '1', ip],
    stdout: 'null',
    stderr: 'null',
  }).output();
  return out.code === 0;
}

async function runFlasherOrThrow(
  flasher: SpiFlasherConfig,
  shellScript: string,
  opts: { stdin?: Uint8Array; timeoutSec?: number } = {},
): Promise<Uint8Array> {
  const res = await runSshShell(flasher.ip, flasher.ssh, shellScript, opts);
  if (res.code !== 0) {
    const stderr = new TextDecoder().decode(res.stderr).trim();
    const stdout = new TextDecoder().decode(res.stdout).trim();
    const detail = stderr || stdout;
    throw new Error(`SPI flasher command failed (exit ${res.code})${detail ? `: ${detail}` : ''}`);
  }
  return res.stdout;
}

async function ensureBoardUnpowered(cfg: LabConfig, flasher: SpiFlasherConfig, skipPowerOff: boolean): Promise<void> {
  if (!skipPowerOff) {
    const plug = requirePowerPlug(cfg);
    console.error(`[lab:spi] Cutting AC power via ${plug.entity_id}...`);
    const status = await setSwitchState(plug, 'off');
    if (status.state !== 'off') {
      throw new Error(`Smart plug ${plug.entity_id} failed to turn off (state=${status.state})`);
    }
    if (status.power_watts !== null && status.power_watts > MAX_SAFE_OFF_WATTS) {
      throw new Error(
        `Refusing to close SPI relays: ${plug.entity_id} still reports ${status.power_watts} W (> ${MAX_SAFE_OFF_WATTS} W)`,
      );
    }
    if (flasher.power_off_wait_sec > 0) {
      console.error(`[lab:spi] Waiting ${flasher.power_off_wait_sec}s for 3.3V_SB capacitor discharge...`);
      await new Promise((r) => setTimeout(r, Math.round(flasher.power_off_wait_sec * 1000)));
    }
    const postWait = await readPlugStatus(plug);
    if (postWait.state !== 'off' || (postWait.power_watts !== null && postWait.power_watts > MAX_SAFE_OFF_WATTS)) {
      throw new Error(
        `Refusing to close SPI relays: post-wait smart plug state=${postWait.state}, watts=${postWait.power_watts}`,
      );
    }
  } else {
    console.error('[lab:spi] WARNING: --skip-power-off set; checking BMC offline only.');
  }

  if (cfg.bmc?.ip) {
    const bmcUp = await isHostReachableByPing(cfg.bmc.ip);
    if (bmcUp) {
      throw new Error(
        `Refusing to close SPI relays: BMC ${cfg.bmc.ip} still responds to ping (3.3V_SB standby rail is energized!)`,
      );
    }
  }
}

async function forceRelaysOffQuiet(flasher: SpiFlasherConfig): Promise<void> {
  try {
    await runSshShell(flasher.ip, flasher.ssh, `${shellQuote(flasher.command)} relays-off`, { timeoutSec: 10 });
  } catch {
    // Best-effort safety cleanup on error path.
  }
}

function parseDivisor(raw: string | undefined, fallback: number): number {
  if (raw === undefined) return fallback;
  const val = Number(raw);
  if (!Number.isInteger(val) || val < 2 || val > 256) {
    throw new Error(`Invalid --divisor value: ${raw} (expected integer 2..256)`);
  }
  return val;
}

function usage(): string {
  return [
    'Usage: deno task lab:spi <command> [args] [options]',
    '',
    'Commands:',
    '  status                         Show flasher config, remote SPI rig status, and AC plug state',
    '  relays-off                     Force all SPI relays OPEN (safe for host boot)',
    '  test-click                     Click relays sequentially on the flasher host',
    '  probe                          Cut AC, verify 0 W + BMC offline, and probe SPI chip ID',
    '  read <out.bin>                 Cut AC, read flash image to local file, and verify SHA-256',
    '  write <in.rom>                 Validate ROM, cut AC, upload, flash+verify, and reopen relays',
    '  uart-tail                      Show recent COM1 UART log captured on the flasher host',
    '  uart-clear                     Truncate the COM1 UART log on the flasher host before a fresh boot',
    '',
    'Options:',
    '  --config <path>                Path to local lab-hosts YAML file',
    '  --profile <name>               Load docs/lab-hosts.local-<name>.yaml',
    '  --bios-only                    Read/write only the IFD bios region (--ifd -i bios)',
    '  --divisor <N>                  Override FT2232H SPI clock divisor (60 MHz / N)',
    '  --lines <N>                    Number of lines for uart-tail (default: 120)',
    '  --bytes <N>                    Tail last N bytes instead of lines for uart-tail',
    '  --power-on                     Turn AC smart plug back ON after relays reopen',
    '  --skip-power-off               Skip smart plug cutoff (only if AC is physically unplugged)',
    '  --allow-unverified-rom         Skip IFD/FIT signature validation on write (32 MiB size still enforced)',
    '  -h, --help                     Show this help',
  ].join('\n');
}

async function main(): Promise<void> {
  const args = parseArgs(Deno.args, {
    string: ['config', 'profile', 'divisor', 'lines', 'bytes'],
    boolean: ['bios-only', 'power-on', 'skip-power-off', 'allow-unverified-rom', 'help'],
    alias: { h: 'help' },
  });

  if (args.help || args._.length === 0) {
    console.log(usage());
    Deno.exit(args.help ? 0 : 2);
  }

  const command = String(args._[0]);
  const cfg = await loadLabConfig(args.config, args.profile);
  const flasher = requireSpiFlasher(cfg);
  const divisor = parseDivisor(args.divisor, flasher.divisor);
  const remoteCmd = shellQuote(flasher.command);

  if (command === 'status') {
    console.log(
      `Configured flasher: ${flasher.provider} (${flasher.ssh.user}@${flasher.ip}, cmd=${flasher.command}, chip=${flasher.chip}, divisor=${flasher.divisor})`,
    );
    if (flasher.uart_device) {
      console.log(`Configured UART:    ${flasher.uart_device} @ ${flasher.uart_baud} baud`);
    }
    if (cfg.recovery?.power_plug?.configured) {
      const plugStatus = await readPlugStatus(cfg.recovery.power_plug);
      const watts = plugStatus.power_watts !== null ? ` (${plugStatus.power_watts} W)` : '';
      console.log(`Smart plug:         ${plugStatus.entity_id} = ${plugStatus.state}${watts}`);
    }
    if (cfg.bmc?.ip) {
      const bmcUp = await isHostReachableByPing(cfg.bmc.ip);
      console.log(`BMC (${cfg.bmc.ip}): ${bmcUp ? 'reachable' : 'offline'}`);
    }
    const out = await runFlasherOrThrow(flasher, `${remoteCmd} status`);
    console.log(new TextDecoder().decode(out).trimEnd());
    return;
  }

  if (command === 'relays-off') {
    const out = await runFlasherOrThrow(flasher, `${remoteCmd} relays-off`);
    console.log(new TextDecoder().decode(out).trimEnd());
    return;
  }

  if (command === 'uart-tail') {
    const logPath = shellQuote(flasher.uart_log);
    let tailCmd: string;
    if (args.bytes !== undefined) {
      const n = Number(args.bytes);
      if (!Number.isInteger(n) || n < 1) {
        throw new Error(`Invalid --bytes value: ${args.bytes} (expected positive integer)`);
      }
      tailCmd = `tail -c ${n} ${logPath}`;
    } else {
      const n = args.lines !== undefined ? Number(args.lines) : 120;
      if (!Number.isInteger(n) || n < 1) {
        throw new Error(`Invalid --lines value: ${args.lines} (expected positive integer)`);
      }
      tailCmd = `tail -n ${n} ${logPath}`;
    }
    const out = await runFlasherOrThrow(flasher, tailCmd);
    await Deno.stdout.write(out);
    return;
  }

  if (command === 'uart-clear') {
    const logPath = shellQuote(flasher.uart_log);
    await runFlasherOrThrow(flasher, `: > ${logPath}`);
    console.log(`Cleared ${flasher.ip}:${flasher.uart_log}`);
    return;
  }

  if (command === 'test-click') {
    await ensureBoardUnpowered(cfg, flasher, args['skip-power-off']);
    const out = await runFlasherOrThrow(flasher, `${remoteCmd} test-click`, { timeoutSec: 30 });
    console.log(new TextDecoder().decode(out).trimEnd());
    return;
  }

  if (command === 'probe') {
    await ensureBoardUnpowered(cfg, flasher, args['skip-power-off']);
    try {
      const out = await runFlasherOrThrow(flasher, `${remoteCmd} probe --divisor ${divisor}`, { timeoutSec: 30 });
      console.log(new TextDecoder().decode(out).trimEnd());
    } finally {
      await forceRelaysOffQuiet(flasher);
    }
    if (args['power-on']) {
      const plug = requirePowerPlug(cfg);
      const st = await setSwitchState(plug, 'on');
      console.log(`[lab:spi] AC restored: ${st.entity_id} = ${st.state}`);
    }
    return;
  }

  if (command === 'read') {
    const outPathRaw = args._[1];
    if (!outPathRaw) {
      console.error(`Missing <out.bin> argument\n\n${usage()}`);
      Deno.exit(2);
    }
    const outPath = resolve(String(outPathRaw));
    const remoteTmp = `/tmp/imb760-spi-read-${Date.now()}.bin`;
    const biosFlag = args['bios-only'] ? ' --bios-only' : '';

    await ensureBoardUnpowered(cfg, flasher, args['skip-power-off']);
    try {
      const readOut = await runFlasherOrThrow(
        flasher,
        `${remoteCmd} read ${shellQuote(remoteTmp)}${biosFlag} --divisor ${divisor}`,
        { timeoutSec: 180 },
      );
      console.error(new TextDecoder().decode(readOut).trimEnd());

      const remoteHashOut = await runFlasherOrThrow(
        flasher,
        `sha256sum ${shellQuote(remoteTmp)} | awk '{print $1}'`,
      );
      const remoteHash = new TextDecoder().decode(remoteHashOut).trim();

      const data = await runFlasherOrThrow(flasher, `cat ${shellQuote(remoteTmp)}`, { timeoutSec: 120 });
      const localHash = await sha256Hex(data);
      if (localHash !== remoteHash) {
        throw new Error(`SHA-256 mismatch transferring dump: remote=${remoteHash}, local=${localHash}`);
      }
      await Deno.writeFile(outPath, data);
      console.log(`Saved ${data.byteLength} bytes to ${outPath} (sha256=${localHash})`);
    } finally {
      await runSshShell(flasher.ip, flasher.ssh, `rm -f ${shellQuote(remoteTmp)}`, { timeoutSec: 10 }).catch(() => {});
      await forceRelaysOffQuiet(flasher);
    }
    if (args['power-on']) {
      const plug = requirePowerPlug(cfg);
      const st = await setSwitchState(plug, 'on');
      console.log(`[lab:spi] AC restored: ${st.entity_id} = ${st.state}`);
    }
    return;
  }

  if (command === 'write') {
    const inPathRaw = args._[1];
    if (!inPathRaw) {
      console.error(`Missing <in.rom> argument\n\n${usage()}`);
      Deno.exit(2);
    }
    const inPath = resolve(String(inPathRaw));
    const rom = await Deno.readFile(inPath);
    validateSpiRomImage(rom, inPath, args['allow-unverified-rom']);
    const localHash = await sha256Hex(rom);
    console.error(`[lab:spi] Validated ${inPath} (${rom.byteLength} bytes, sha256=${localHash})`);

    const remoteTmp = `/tmp/imb760-spi-write-${Date.now()}.rom`;
    const biosFlag = args['bios-only'] ? ' --bios-only' : '';

    await ensureBoardUnpowered(cfg, flasher, args['skip-power-off']);
    try {
      console.error(`[lab:spi] Uploading ROM to ${flasher.ip}:${remoteTmp}...`);
      await runFlasherOrThrow(flasher, `cat > ${shellQuote(remoteTmp)}`, { stdin: rom, timeoutSec: 120 });

      const remoteHashOut = await runFlasherOrThrow(
        flasher,
        `sha256sum ${shellQuote(remoteTmp)} | awk '{print $1}'`,
      );
      const remoteHash = new TextDecoder().decode(remoteHashOut).trim();
      if (remoteHash !== localHash) {
        throw new Error(`SHA-256 mismatch after upload: local=${localHash}, remote=${remoteHash}`);
      }

      console.error(
        `[lab:spi] Flashing ${args['bios-only'] ? 'BIOS region' : 'full 32 MiB SPI'} (divisor=${divisor})...`,
      );
      const writeOut = await runFlasherOrThrow(
        flasher,
        `${remoteCmd} write ${shellQuote(remoteTmp)}${biosFlag} --divisor ${divisor}`,
        { timeoutSec: 300 },
      );
      console.log(new TextDecoder().decode(writeOut).trimEnd());
    } finally {
      await runSshShell(flasher.ip, flasher.ssh, `rm -f ${shellQuote(remoteTmp)}`, { timeoutSec: 10 }).catch(() => {});
      await forceRelaysOffQuiet(flasher);
    }
    if (args['power-on']) {
      const plug = requirePowerPlug(cfg);
      const st = await setSwitchState(plug, 'on');
      console.log(`[lab:spi] AC restored: ${st.entity_id} = ${st.state}`);
    }
    return;
  }

  console.error(`Unknown command: ${command}\n\n${usage()}`);
  Deno.exit(2);
}

if (import.meta.main) {
  try {
    await main();
  } catch (error) {
    console.error(error instanceof Error ? error.message : String(error));
    Deno.exit(1);
  }
}
