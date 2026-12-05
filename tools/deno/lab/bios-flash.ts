import { parseArgs } from '@std/cli/parse-args';
import { join, resolve } from '@std/path';
import {
  bmcFetch,
  type LabConfig,
  loadLabConfig,
  repoRoot,
  runHostShell,
  runHostShellOrThrow,
  runIpmi,
} from './config.ts';
import { buildFat32Image } from './fat32.ts';

const EXPECTED_ROM_SIZE = 32 * 1024 * 1024; // 32 MiB SPI ROM
const FLASH_DESCRIPTOR_MAGIC = 0x0ff0a55a;

function validateRomImage(rom: Uint8Array, path: string): void {
  if (rom.length !== EXPECTED_ROM_SIZE) {
    throw new Error(`Invalid ROM size for ${path}: expected ${EXPECTED_ROM_SIZE} bytes (32 MiB), got ${rom.length}`);
  }
  const view = new DataView(rom.buffer, rom.byteOffset, rom.byteLength);
  const magic = view.getUint32(0x10, true);
  if (magic !== FLASH_DESCRIPTOR_MAGIC) {
    throw new Error(
      `Invalid Intel Flash Descriptor signature at 0x10 in ${path}: expected 0x${
        FLASH_DESCRIPTOR_MAGIC.toString(16)
      }, got 0x${magic.toString(16)}`,
    );
  }
  // Verify hardware x86 FIT pointer at 0xFFFFFFC0 (SPI 0x01FFFFC0) points directly to "_FIT_   ".
  const fitPtr = view.getUint32(0x01ffffc0, true);
  const fitOff = (fitPtr - 0xfe000000) >>> 0;
  const fitSig = fitOff + 8 <= rom.length ? new TextDecoder().decode(rom.subarray(fitOff, fitOff + 8)) : '';
  if (fitSig !== '_FIT_   ') {
    throw new Error(
      `Refusing to flash ${path}: FIT pointer at 0x01FFFFC0 (0x${fitPtr.toString(16)} -> SPI 0x${
        fitOff.toString(16)
      }) does not point to "_FIT_   "`,
    );
  }
}

export function buildStartupNsh(afuFlags: string): string {
  const lines = [
    '@echo -off',
    'echo === IMB760 Zero-Touch BIOS Flash ===',
    'for %d in fs0 fs1 fs2 fs3 fs4 fs5 fs6 fs7',
    '  if exist %d:\\BIOS.ROM then',
    '    if exist %d:\\AFUEFI64.EFI then',
    '      %d:',
    '      echo Found BIOS.ROM on %d:',
    `      AFUEFI64.EFI BIOS.ROM ${afuFlags}`,
    '    endif',
    '  endif',
    'endfor',
    'echo ERROR: BIOS.ROM / AFUEFI64.EFI not found on fs0..fs7',
  ];
  return lines.join('\r\n') + '\r\n';
}

async function detectSourceIpFor(targetIp: string): Promise<string> {
  const out = await new Deno.Command('ip', {
    args: ['route', 'get', targetIp],
    stdout: 'piped',
    stderr: 'piped',
  }).output();
  if (out.code !== 0) {
    throw new Error(`Could not detect local source IP for ${targetIp}; pass --serve-ip <ip>`);
  }
  const text = new TextDecoder().decode(out.stdout);
  const match = /\bsrc\s+(\d+\.\d+\.\d+\.\d+)\b/.exec(text);
  if (!match) {
    throw new Error(`Could not parse source IP from "ip route get ${targetIp}"; pass --serve-ip <ip>`);
  }
  return match[1];
}

function startRangeServer(image: Uint8Array<ArrayBuffer>): {
  server: Deno.HttpServer<Deno.NetAddr>;
  port: number;
  getBytesServed: () => number;
  getRequestCount: () => number;
} {
  let bytesServed = 0;
  let requestCount = 0;

  const server = Deno.serve({ hostname: '0.0.0.0', port: 0, onListen() {} }, (req) => {
    const url = new URL(req.url);
    if (url.pathname !== '/bios-flash.img') {
      return new Response('Not Found\n', { status: 404 });
    }
    requestCount++;
    const total = image.byteLength;
    const baseHeaders: Record<string, string> = {
      'Accept-Ranges': 'bytes',
      'Content-Type': 'application/octet-stream',
      'Cache-Control': 'no-store',
    };

    if (req.method === 'HEAD') {
      return new Response(null, {
        status: 200,
        headers: { ...baseHeaders, 'Content-Length': String(total) },
      });
    }

    const range = req.headers.get('range');
    if (range) {
      const m = /^bytes=(\d+)-(\d*)$/.exec(range.trim());
      if (!m) {
        return new Response('Invalid Range\n', {
          status: 416,
          headers: { 'Content-Range': `bytes */${total}` },
        });
      }
      const start = Number(m[1]);
      const end = m[2] ? Math.min(Number(m[2]), total - 1) : total - 1;
      if (start >= total || end < start) {
        return new Response('Range Not Satisfiable\n', {
          status: 416,
          headers: { 'Content-Range': `bytes */${total}` },
        });
      }
      const slice = image.subarray(start, end + 1);
      bytesServed += slice.byteLength;
      return new Response(slice, {
        status: 206,
        headers: {
          ...baseHeaders,
          'Content-Length': String(slice.byteLength),
          'Content-Range': `bytes ${start}-${end}/${total}`,
        },
      });
    }

    bytesServed += total;
    return new Response(image, {
      status: 200,
      headers: { ...baseHeaders, 'Content-Length': String(total) },
    });
  });

  return {
    server,
    port: server.addr.port,
    getBytesServed: () => bytesServed,
    getRequestCount: () => requestCount,
  };
}

async function vmediaMountHd(cfg: LabConfig, url: string): Promise<void> {
  const body = `drive=hd&source=${encodeURIComponent(url)}&readonly=1`;
  const resp = await bmcFetch(cfg, '/vmedia/mount', {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body,
  });
  const text = await resp.text();
  if (!resp.ok) {
    throw new Error(`BMC /vmedia/mount failed (HTTP ${resp.status}): ${text.trim()}`);
  }
}

async function vmediaUnmountHd(cfg: LabConfig): Promise<void> {
  try {
    await bmcFetch(cfg, '/vmedia/unmount', {
      method: 'POST',
      headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
      body: 'drive=hd',
    });
  } catch {
    // Best-effort cleanup
  }
}

async function readLastPostCode(cfg: LabConfig): Promise<string | null> {
  try {
    const resp = await bmcFetch(cfg, '/post-codes', {}, 3000);
    if (!resp.ok) return null;
    const lines = (await resp.text()).trim().split('\n').filter(Boolean);
    return lines.length > 0 ? lines[lines.length - 1] : null;
  } catch {
    return null;
  }
}

async function saveFrameSnapshot(cfg: LabConfig, path: string): Promise<boolean> {
  try {
    const resp = await bmcFetch(cfg, '/frame.jpg', {}, 5000);
    if (!resp.ok) return false;
    const bytes = new Uint8Array(await resp.arrayBuffer());
    if (bytes.length < 100) return false;
    await Deno.writeFile(path, bytes);
    return true;
  } catch {
    return false;
  }
}

async function findEfiShellBootNum(cfg: LabConfig): Promise<string> {
  const out = await runHostShellOrThrow(cfg, 'efibootmgr');
  for (const line of out.split('\n')) {
    const m = /^Boot([0-9A-Fa-f]{4})\*?\s+(.+)$/.exec(line.trim());
    if (m && /efi shell/i.test(m[2])) {
      return m[1].toUpperCase();
    }
  }
  throw new Error(`Built-in EFI Shell boot entry not found in efibootmgr:\n${out.trim()}`);
}

async function getHostInfo(cfg: LabConfig): Promise<
  {
    bootId: string;
    biosVersion: string;
    hasBridgeState: boolean;
    hasFactoryDefaults: boolean;
    hasGoldenSnapshot: boolean;
  } | null
> {
  const res = await runHostShell(
    cfg,
    [
      'printf "BOOT=%s\\n" "$(cat /proc/sys/kernel/random/boot_id)"',
      'printf "BIOS=%s\\n" "$(cat /sys/class/dmi/id/bios_version 2>/dev/null || echo unknown)"',
      'test -f /sys/firmware/efi/efivars/BiosStateLabState-3f143cec-91e2-4b9a-90f3-ce93556a1d42 && echo BRIDGE=1 || echo BRIDGE=0',
      'test -f /sys/firmware/efi/efivars/BslFactoryDefaults-2ad85717-6422-46e7-9d3f-a4e2f8d278d9 && echo FACTORY=1 || echo FACTORY=0',
      'test -f /sys/firmware/efi/efivars/BslRollbackGolden-2ad85717-6422-46e7-9d3f-a4e2f8d278d9 && echo GOLDEN=1 || echo GOLDEN=0',
    ].join('; '),
    { timeoutSec: 5 },
  );
  if (res.code !== 0) return null;
  const kv = new Map<string, string>();
  for (const line of new TextDecoder().decode(res.stdout).split('\n')) {
    const eq = line.indexOf('=');
    if (eq > 0) kv.set(line.slice(0, eq), line.slice(eq + 1).trim());
  }
  const bootId = kv.get('BOOT');
  if (!bootId) return null;
  return {
    bootId,
    biosVersion: kv.get('BIOS') ?? 'unknown',
    hasBridgeState: kv.get('BRIDGE') === '1',
    hasFactoryDefaults: kv.get('FACTORY') === '1',
    hasGoldenSnapshot: kv.get('GOLDEN') === '1',
  };
}

function usage(): string {
  return [
    'Usage: deno task lab:bios-flash <rom-path> [options]',
    '',
    'Zero-touch UEFI BIOS flash over BMC Native Virtual Media (HTTP Range HD).',
    'Builds an in-memory MBR+FAT32 image with AFUEFI64.EFI, BIOS.ROM, and STARTUP.NSH,',
    'mounts it via BMC /vmedia/mount, sets efibootmgr --bootnext to Built-in EFI Shell,',
    'reboots the host, monitors POST codes + transfer progress, and verifies the new BIOS.',
    '',
    'Options:',
    '  --config <path>          Path to local lab-hosts YAML file',
    '  --profile <name>         Load docs/lab-hosts.local-<name>.yaml',
    '  --afu <path>             Path to AfuEfix64.efi (default: original/files/AfuEfix64.efi)',
    '  --afu-flags <flags>      AFUEFI flags (default: "/P /B /N /K /X /REBOOT")',
    '  --serve-ip <ip>          Local IP reachable from BMC (auto-detected via ip route get)',
    '  --boot-num <XXXX>        Explicit efibootmgr BootXXXX for EFI Shell (auto-detected)',
    '  --ipmi-reset             Reset via IPMI instead of OS reboot',
    '  --expect-version <str>   Fail if post-flash DMI bios_version does not contain <str>',
    '  --timeout <sec>          Wait timeout in seconds (default: 600)',
    '  --frame-dir <dir>        Save periodic /frame.jpg snapshots while flashing',
    '  --mount-only             Mount FAT32 image on BMC HD and wait (no reboot)',
    '  --dry-run                Build & validate image + check host, without mounting or rebooting',
    '  --json                   Emit final result as JSON',
    '  -h, --help               Show this help',
  ].join('\n');
}

async function main(): Promise<void> {
  const args = parseArgs(Deno.args, {
    string: [
      'config',
      'profile',
      'afu',
      'afu-flags',
      'serve-ip',
      'boot-num',
      'expect-version',
      'timeout',
      'frame-dir',
    ],
    boolean: ['ipmi-reset', 'mount-only', 'dry-run', 'json', 'help'],
    default: { 'afu-flags': '/P /B /N /K /X /REBOOT', timeout: '600' },
    alias: { h: 'help' },
  });

  if (args.help || args._.length === 0) {
    console.log(usage());
    Deno.exit(args.help ? 0 : 2);
  }

  const romPath = resolve(String(args._[0]));
  const afuPath = resolve(args.afu ?? join(repoRoot(), 'original/files/AfuEfix64.efi'));
  const afuFlags = args['afu-flags'];
  const timeoutSec = Number(args.timeout);

  const [romBytes, afuBytes] = await Promise.all([
    Deno.readFile(romPath),
    Deno.readFile(afuPath),
  ]);
  validateRomImage(romBytes, romPath);

  const startupNsh = buildStartupNsh(afuFlags);
  const fat32Image = buildFat32Image([
    { name: 'AFUEFI64.EFI', data: afuBytes },
    { name: 'BIOS.ROM', data: romBytes },
    { name: 'STARTUP.NSH', data: new TextEncoder().encode(startupNsh) },
  ]);

  const cfg = await loadLabConfig(args.config, args.profile);
  if (!cfg.bmc) throw new Error('Lab config is missing bmc section');

  const serveIp = args['serve-ip'] ?? await detectSourceIpFor(cfg.bmc.ip);
  const preInfo = await getHostInfo(cfg);
  const shellBootNum = args['boot-num'] ?? (preInfo ? await findEfiShellBootNum(cfg) : null);

  if (args['dry-run']) {
    const info = {
      dryRun: true,
      romPath,
      romBytes: romBytes.length,
      afuPath,
      fat32ImageBytes: fat32Image.length,
      serveIp,
      preHost: preInfo,
      shellBootNum,
      afuFlags,
    };
    if (args.json) console.log(JSON.stringify(info, null, 2));
    else {
      console.log(`Dry run OK:`);
      console.log(`  ROM:       ${romPath} (${(romBytes.length / 1048576).toFixed(1)} MiB, IFD signature valid)`);
      console.log(
        `  FAT32 img: ${(fat32Image.length / 1048576).toFixed(1)} MiB (AFUEFI64.EFI + BIOS.ROM + STARTUP.NSH)`,
      );
      console.log(`  Serve IP:  ${serveIp} -> BMC ${cfg.bmc.ip}`);
      console.log(`  Host BIOS: ${preInfo?.biosVersion ?? '(host offline)'}  EFI Shell: Boot${shellBootNum ?? 'n/a'}`);
    }
    return;
  }

  const httpSrv = startRangeServer(fat32Image);
  const imageUrl = `http://${serveIp}:${httpSrv.port}/bios-flash.img`;
  console.error(`[vmedia] Serving ${(fat32Image.length / 1048576).toFixed(1)} MiB FAT32 image at ${imageUrl}`);

  try {
    await vmediaMountHd(cfg, imageUrl);
    console.error(`[vmedia] Mounted drive=hd on BMC ${cfg.bmc.ip}`);

    if (args['mount-only']) {
      console.error('Mounted in --mount-only mode. Press Ctrl-C to unmount and stop.');
      await new Promise<void>((resolveSig) => {
        Deno.addSignalListener('SIGINT', () => resolveSig());
        Deno.addSignalListener('SIGTERM', () => resolveSig());
      });
      return;
    }

    if (!args['ipmi-reset']) {
      if (!shellBootNum) {
        throw new Error('Could not find Built-in EFI Shell boot entry; pass --boot-num or --ipmi-reset');
      }
      await runHostShellOrThrow(cfg, `sudo efibootmgr --bootnext ${shellBootNum}`);
      console.error(`[host] Set BootNext=${shellBootNum} (Built-in EFI Shell) and rebooting...`);
      await runHostShell(cfg, 'sudo nohup sh -c "sleep 1; reboot" >/dev/null 2>&1 &');
    } else {
      console.error('[bmc] Triggering IPMI chassis power reset...');
      await runIpmi(cfg, ['chassis', 'power', 'reset']);
    }

    if (args['frame-dir']) {
      await Deno.mkdir(args['frame-dir'], { recursive: true });
    }

    const start = Date.now();
    const deadline = start + timeoutSec * 1000;
    let lastPost = '';
    let lastMiB = -1;
    let sawDown = false;
    let frameIdx = 0;
    let lastFrameAt = 0;
    let postInfo: Awaited<ReturnType<typeof getHostInfo>> = null;

    while (Date.now() < deadline) {
      await new Promise((r) => setTimeout(r, 3000));
      const elapsed = Math.round((Date.now() - start) / 1000);

      const mib = Math.floor(httpSrv.getBytesServed() / (1024 * 1024));
      if (mib > lastMiB && mib > 0) {
        lastMiB = mib;
        console.error(`[+${elapsed}s] vmedia served ${mib} MiB (${httpSrv.getRequestCount()} HTTP reqs)`);
      }

      const post = await readLastPostCode(cfg);
      if (post && post !== lastPost) {
        lastPost = post;
        console.error(`[+${elapsed}s] POST: ${post}`);
      }

      if (args['frame-dir'] && Date.now() - lastFrameAt >= 15_000) {
        lastFrameAt = Date.now();
        const fp = join(args['frame-dir'], `frame-${String(++frameIdx).padStart(3, '0')}-${elapsed}s.jpg`);
        await saveFrameSnapshot(cfg, fp);
      }

      const cur = await getHostInfo(cfg);
      if (!cur) {
        if (!sawDown) {
          sawDown = true;
          console.error(`[+${elapsed}s] Host offline (entering UEFI Shell & flashing)...`);
        }
        continue;
      }
      if (!preInfo || cur.bootId !== preInfo.bootId) {
        postInfo = cur;
        console.error(`[+${elapsed}s] Host online! BIOS="${cur.biosVersion}" boot_id=${cur.bootId}`);
        break;
      }
    }

    if (!postInfo) {
      throw new Error(
        `Timed out after ${timeoutSec}s waiting for host to return after BIOS flash (served ${
          (httpSrv.getBytesServed() / 1048576).toFixed(1)
        } MiB, last POST: ${lastPost || 'n/a'})`,
      );
    }

    const versionMatched = !args['expect-version'] || postInfo.biosVersion.includes(args['expect-version']);
    const result = {
      previousBiosVersion: preInfo?.biosVersion ?? null,
      biosVersion: postInfo.biosVersion,
      bootId: postInfo.bootId,
      vmediaBytesServed: httpSrv.getBytesServed(),
      hasBridgeState: postInfo.hasBridgeState,
      hasFactoryDefaults: postInfo.hasFactoryDefaults,
      hasGoldenSnapshot: postInfo.hasGoldenSnapshot,
      versionMatched,
    };

    if (args.json) {
      console.log(JSON.stringify(result, null, 2));
    } else {
      console.log(`BIOS flash complete!`);
      console.log(`  Previous BIOS:      ${result.previousBiosVersion ?? 'n/a'}`);
      console.log(`  New BIOS:           ${result.biosVersion}`);
      console.log(`  VMedia transferred: ${(result.vmediaBytesServed / 1048576).toFixed(1)} MiB`);
      console.log(`  BiosStateLabState:  ${result.hasBridgeState ? 'OK' : 'MISSING'}`);
      console.log(`  BslFactoryDefaults: ${result.hasFactoryDefaults ? 'OK' : 'MISSING'}`);
      console.log(`  BslRollbackGolden:  ${result.hasGoldenSnapshot ? 'OK' : 'MISSING'}`);
    }

    if (!versionMatched) {
      throw new Error(
        `Expected BIOS version containing "${args['expect-version']}", got "${postInfo.biosVersion}"`,
      );
    }
  } finally {
    await vmediaUnmountHd(cfg);
    await httpSrv.server.shutdown();
    console.error('[vmedia] Unmounted drive=hd and stopped local HTTP server.');
  }
}

if (import.meta.main) {
  try {
    await main();
  } catch (error) {
    console.error(error instanceof Error ? error.message : String(error));
    Deno.exit(1);
  }
}
