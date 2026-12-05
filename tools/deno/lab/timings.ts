import { parseArgs } from '@std/cli/parse-args';
import { type LabConfig, loadLabConfig, runHostShellOrThrow } from './config.ts';

// Ice Lake-SP (10nm Server) PCI IDs & MMIO layout verified against UncoreInitPeim.efi and live IMB760.
export const ICX_SAD_VENDOR = 0x8086;
export const ICX_SAD_DEVICE = 0x3451; // Bus 0x7e / 0xfe dev 00.1 (MMIO_BASE + IMC0..3 BARs)
export const ICX_PCU_DEVICE = 0x3459; // Bus 0x7f / 0xff dev 1e.1 (MC_BIOS_REQ / MC_BIOS_DATA)

export const IMC_COUNT_PER_SOCKET = 4;
export const CHANNELS_PER_IMC = 2;
export const CHANNEL_BASE_OFFSET = 0x20000;
export const CHANNEL_STRIDE = 0x4000;

export interface SadSocketInfo {
  socket: number;
  pciAddr: string;
  mmioBase: bigint;
  imcBases: bigint[];
}

export interface PcuClockInfo {
  socket: number;
  pciAddr: string;
  mcBiosReqRaw: number;
  mcBiosDataRaw: number;
  ratio: number;
  refclkMHz: number;
  ddrMts: number;
  ddrClockMHz: number;
  tckNs: number;
}

export interface DimmSlotInfo {
  slot: number;
  populated: boolean;
  ranks: number;
  rawMtr: number;
}

export interface ChannelRawRegisters {
  dimmMtr0: number; // +0x080c
  dimmMtr1: number; // +0x0810
  tcrftp: number; // +0x1820 (tREFI, tRFC)
  tcsrftp: number; // +0x1824
  tcrap: number; // +0x288c
  tTurnaroundSg: number; // +0x28a4 (RRSG, WWSG, RWSG, WRSG)
  tTurnaroundSr: number; // +0x28a8 (RRSR, WWSR, RWSR, WRSR)
  tTurnaroundDr: number; // +0x28ac (RRDR, WWDR, RWDR, WRDR)
  tTurnaroundDs: number; // +0x28b0 (RRDS, WWDS, RWDS, WRDS)
  tTurnaroundDd: number; // +0x28b4 (RRDD, WWDD, RWDD, WRDD)
  tRcd: number; // +0x28b8 (tRCD_RD, tRCD_WR)
  tRrdFaw: number; // +0x28bc (tRRD_S, tRRD_L, tFAW)
  tClCwl: number; // +0x28c0 (tCL, tCWL)
  tRtpWr: number; // +0x28c4 (tRTP, tWR)
  tRpRcRas: number; // +0x28c8 (tRP, tRC, tRAS)
  tRdWrPre: number; // +0x28cc (tRDPRE, tWRAP, tWRPRE)
  tPowerDown: number; // +0x28e8 (tWRPDEN, tRDPDEN, tXP, tCKE, tPRPDEN)
  tTimingMode: number; // +0x28ec (Command Rate 1N/2N/3N)
}

export interface DecodedChannelTimings {
  socket: number;
  imc: number;
  channel: number;
  mmioBase: string;
  populated: boolean;
  dimms: DimmSlotInfo[];
  commandRate: '1N' | '2N' | '3N';
  primary: {
    tCL: number;
    tRCD_RD: number;
    tRCD_WR: number;
    tRP: number;
    tRAS: number;
    tRC: number;
    tCWL: number;
  };
  refresh: {
    tRFC: number;
    tRFC_ns: number | null;
    tREFI: number;
    tREFI_us: number | null;
  };
  secondary: {
    tWR: number;
    tRTP: number;
    tRRD_S: number;
    tRRD_L: number;
    tFAW: number;
    tWTR_L: number;
    tWTR_S: number;
    tCCD_L: number;
    tCCD_S: number;
    tCKE: number;
    tXP: number;
    tPRPDEN: number;
    tRDPDEN: number;
    tWRPDEN: number;
    tRDPRE: number;
    tWRPRE: number;
    tWRAP: number;
  };
  turnarounds: {
    sameBankGroup: { tRRSG: number; tWWSG: number; tRWSG: number; tWRSG: number };
    sameRank: { tRRSR: number; tWWSR: number; tRWSR: number; tWRSR: number };
    diffRank: { tRRDR: number; tWWDR: number; tRWDR: number; tWRDR: number };
    diffDimm: { tRRDD: number; tWWDD: number; tRWDD: number; tWRDD: number };
    subRank: { tRRDS: number; tWWDS: number; tRWDS: number; tWRDS: number };
  };
  raw: Record<string, string>;
}

export interface TimingsReport {
  sockets: Array<{
    socket: number;
    sadPci: string;
    mmioBase: string;
    clock: PcuClockInfo | null;
    channels: DecodedChannelTimings[];
  }>;
}

function readU32LE(bytes: Uint8Array, offset: number): number {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  return view.getUint32(offset, true);
}

export function hexToBytes(hex: string): Uint8Array {
  const clean = hex.replace(/\s+/g, '');
  if (clean.length % 2 !== 0) {
    throw new Error(`Invalid hex length (${clean.length})`);
  }
  const out = new Uint8Array(clean.length / 2);
  for (let i = 0; i < out.length; i++) {
    out[i] = parseInt(clean.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

export function parseSadPciConfig(socket: number, pciAddr: string, configBytes: Uint8Array): SadSocketInfo {
  if (configBytes.length < 0xe8) {
    throw new Error(`SAD PCI config too short (${configBytes.length} bytes) for ${pciAddr}`);
  }
  const mmioBaseRaw = readU32LE(configBytes, 0xd0);
  const mmioBase = BigInt(mmioBaseRaw & 0x1fffffff) << 23n;
  const imcBases: bigint[] = [];
  for (let i = 0; i < IMC_COUNT_PER_SOCKET; i++) {
    const bar = readU32LE(configBytes, 0xd8 + i * 4);
    const offset = BigInt(bar & 0x7ff) << 12n;
    imcBases.push(mmioBase + offset);
  }
  return { socket, pciAddr, mmioBase, imcBases };
}

export function parsePcuPciConfig(socket: number, pciAddr: string, configBytes: Uint8Array): PcuClockInfo {
  if (configBytes.length < 0xe0) {
    throw new Error(`PCU PCI config too short (${configBytes.length} bytes) for ${pciAddr}`);
  }
  const mcBiosReqRaw = readU32LE(configBytes, 0x98);
  const mcBiosDataRaw = readU32LE(configBytes, 0xdc);
  // Verified on live IMB760 at DDR4-2133 (0x10) and DDR4-2000 (0x114):
  // +0x98 (MC_BIOS_REQ) carries the active QCLK ratio and refclk bit (bit 8: 0=133.33 MHz, 1=100 MHz),
  // whereas +0xdc stays at the boot-default ratio (0x10).
  const effective = (mcBiosReqRaw & 0xff) !== 0 ? mcBiosReqRaw : mcBiosDataRaw;
  const ratio = effective & 0xff;
  const refclkType = (effective >> 8) & 1; // 0 = 133.33 MHz, 1 = 100.00 MHz
  const refclkMHz = refclkType === 1 ? 100.0 : 400.0 / 3.0;
  const ddrMts = Math.round(ratio * refclkMHz);
  const ddrClockMHz = Number(((ratio * refclkMHz) / 2).toFixed(2));
  const tckNs = ddrClockMHz > 0 ? Number((1000 / ddrClockMHz).toFixed(4)) : 0;
  return {
    socket,
    pciAddr,
    mcBiosReqRaw,
    mcBiosDataRaw,
    ratio,
    refclkMHz: Number(refclkMHz.toFixed(2)),
    ddrMts,
    ddrClockMHz,
    tckNs,
  };
}

export function decodeDimmMtr(slot: number, rawMtr: number): DimmSlotInfo {
  const populated = ((rawMtr >>> 15) & 1) === 1;
  const rankBits = (rawMtr >>> 12) & 0x3;
  const ranks = populated ? 1 << rankBits : 0;
  return { slot, populated, ranks, rawMtr };
}

export function decodeChannelTimings(
  socket: number,
  imc: number,
  channel: number,
  mmioBase: bigint,
  regs: ChannelRawRegisters,
  tckNs: number | null,
): DecodedChannelTimings {
  const dimms = [decodeDimmMtr(0, regs.dimmMtr0), decodeDimmMtr(1, regs.dimmMtr1)];
  const populated = dimms.some((d) => d.populated);

  // Command rate from +0x28ec bits[10:9] (verified in UncoreInitPeim sub_FFC878F2)
  const crBits = (regs.tTimingMode >>> 9) & 0x3;
  const commandRate: '1N' | '2N' | '3N' = crBits === 0 ? '1N' : crBits === 1 ? '2N' : '3N';

  // Primary timings (verified in UncoreInitPeim sub_FFC89738)
  const tRCD_RD = regs.tRcd & 0x7f;
  const tRCD_WR = (regs.tRcd >>> 8) & 0x7f;
  const tRRD_S = (regs.tRrdFaw & 0x1f) + 2;
  const tRRD_L = ((regs.tRrdFaw >>> 8) & 0x1f) + 2;
  const tFAW = ((regs.tRrdFaw >>> 16) & 0x3f) + 2;
  const tCL = regs.tClCwl & 0x3f;
  const tCWL = (regs.tClCwl >>> 16) & 0x1f;
  const tRTP = regs.tRtpWr & 0x7f;
  const tWR = (regs.tRtpWr >>> 8) & 0x7f;
  const tRP = regs.tRpRcRas & 0x7f;
  const tRC = (regs.tRpRcRas >>> 8) & 0x7f;
  const tRAS = (regs.tRpRcRas >>> 24) & 0x7f;

  // Refresh timings from +0x1820 (verified in UncoreInitPeim sub_FFC8A404)
  const tREFI = regs.tcrftp & 0x7fff;
  const tRFC = (regs.tcrftp >>> 15) & 0x3ff;
  const tRFC_ns = tckNs !== null && tckNs > 0 ? Number((tRFC * tckNs).toFixed(1)) : null;
  const tREFI_us = tckNs !== null && tckNs > 0 ? Number(((tREFI * tckNs) / 1000).toFixed(2)) : null;

  // Precharge & power-down timings (+0x28cc, +0x28e8)
  const tRDPRE = regs.tRdWrPre & 0x7f;
  const tWRAP = (regs.tRdWrPre >>> 8) & 0x7f;
  const tWRPRE = (regs.tRdWrPre >>> 16) & 0x7f;
  const tWRPDEN = regs.tPowerDown & 0x7f;
  const tRDPDEN = (regs.tPowerDown >>> 8) & 0x7f;
  const tXP = (regs.tPowerDown >>> 16) & 0x7f;
  const tCKE = (regs.tPowerDown >>> 24) & 0xf;
  const tPRPDEN = (regs.tPowerDown >>> 28) & 0x3;

  // Turnarounds (+0x28a4..+0x28b4, all stored as value - 2; verified in sub_FFC888F7 & sub_FFC75FC1)
  const sameBankGroup = {
    tRRSG: (regs.tTurnaroundSg & 0x1f) + 2,
    tWWSG: ((regs.tTurnaroundSg >>> 8) & 0x1f) + 2,
    tRWSG: ((regs.tTurnaroundSg >>> 16) & 0x7f) + 2,
    tWRSG: ((regs.tTurnaroundSg >>> 24) & 0x3f) + 2,
  };
  const sameRank = {
    tRRSR: (regs.tTurnaroundSr & 0xf) + 2,
    tWWSR: ((regs.tTurnaroundSr >>> 8) & 0xf) + 2,
    tRWSR: ((regs.tTurnaroundSr >>> 16) & 0x7f) + 2,
    tWRSR: ((regs.tTurnaroundSr >>> 24) & 0x3f) + 2,
  };
  const diffRank = {
    tRRDR: (regs.tTurnaroundDr & 0x1f) + 2,
    tWWDR: ((regs.tTurnaroundDr >>> 8) & 0x1f) + 2,
    tRWDR: ((regs.tTurnaroundDr >>> 16) & 0x1f) + 2,
    tWRDR: ((regs.tTurnaroundDr >>> 24) & 0x1f) + 2,
  };
  const diffDimm = {
    tRRDD: (regs.tTurnaroundDd & 0x1f) + 2,
    tWWDD: ((regs.tTurnaroundDd >>> 8) & 0x1f) + 2,
    tRWDD: ((regs.tTurnaroundDd >>> 16) & 0x1f) + 2,
    tWRDD: ((regs.tTurnaroundDd >>> 24) & 0x1f) + 2,
  };
  const subRank = {
    tRRDS: (regs.tTurnaroundDs & 0x1f) + 2,
    tWWDS: ((regs.tTurnaroundDs >>> 8) & 0x1f) + 2,
    tRWDS: ((regs.tTurnaroundDs >>> 16) & 0x1f) + 2,
    tWRDS: ((regs.tTurnaroundDs >>> 24) & 0x1f) + 2,
  };

  // Derived standard JEDEC timings proven in sub_FFC75FC1 (tWRSG = tCWL + tWTR_L + BL/2, tWRSR = tCWL + tWTR_S + BL/2)
  const blHalf = 4;
  const tWTR_L = Math.max(0, sameBankGroup.tWRSG - tCWL - blHalf);
  const tWTR_S = Math.max(0, sameRank.tWRSR - tCWL - blHalf);
  const tCCD_L = sameBankGroup.tRRSG;
  const tCCD_S = sameRank.tRRSR;

  const fmt32 = (v: number) => `0x${(v >>> 0).toString(16).padStart(8, '0')}`;

  return {
    socket,
    imc,
    channel,
    mmioBase: `0x${mmioBase.toString(16)}`,
    populated,
    dimms,
    commandRate,
    primary: { tCL, tRCD_RD, tRCD_WR, tRP, tRAS, tRC, tCWL },
    refresh: { tRFC, tRFC_ns, tREFI, tREFI_us },
    secondary: {
      tWR,
      tRTP,
      tRRD_S,
      tRRD_L,
      tFAW,
      tWTR_L,
      tWTR_S,
      tCCD_L,
      tCCD_S,
      tCKE,
      tXP,
      tPRPDEN,
      tRDPDEN,
      tWRPDEN,
      tRDPRE,
      tWRPRE,
      tWRAP,
    },
    turnarounds: { sameBankGroup, sameRank, diffRank, diffDimm, subRank },
    raw: {
      '0x080c': fmt32(regs.dimmMtr0),
      '0x0810': fmt32(regs.dimmMtr1),
      '0x1820': fmt32(regs.tcrftp),
      '0x1824': fmt32(regs.tcsrftp),
      '0x288c': fmt32(regs.tcrap),
      '0x28a4': fmt32(regs.tTurnaroundSg),
      '0x28a8': fmt32(regs.tTurnaroundSr),
      '0x28ac': fmt32(regs.tTurnaroundDr),
      '0x28b0': fmt32(regs.tTurnaroundDs),
      '0x28b4': fmt32(regs.tTurnaroundDd),
      '0x28b8': fmt32(regs.tRcd),
      '0x28bc': fmt32(regs.tRrdFaw),
      '0x28c0': fmt32(regs.tClCwl),
      '0x28c4': fmt32(regs.tRtpWr),
      '0x28c8': fmt32(regs.tRpRcRas),
      '0x28cc': fmt32(regs.tRdWrPre),
      '0x28e8': fmt32(regs.tPowerDown),
      '0x28ec': fmt32(regs.tTimingMode),
    },
  };
}

// Single-roundtrip POSIX shell probe: reads PCI config spaces for 8086:3451 / 8086:3459
// and reads /dev/mem IMC channel pages via dd + od. Zero Python or custom host binaries needed.
function buildDiscoveryScript(): string {
  return [
    'set -e',
    'for d in /sys/bus/pci/devices/*; do',
    '  v=$(cat "$d/vendor" 2>/dev/null || true)',
    '  dev=$(cat "$d/device" 2>/dev/null || true)',
    '  if [ "$v" = "0x8086" ] && { [ "$dev" = "0x3451" ] || [ "$dev" = "0x3459" ]; }; then',
    '    addr=$(basename "$d")',
    '    hex=$(sudo dd if="$d/config" bs=256 count=1 status=none | od -An -tx1 -v | tr -d " \\n")',
    '    printf "PCI %s %s %s\\n" "$dev" "$addr" "$hex"',
    '  fi',
    'done',
  ].join('\n');
}

function buildExactMmioScript(channelBases: Array<{ key: string; addr: bigint }>): string {
  // Dump exact offsets cleanly using a small POSIX helper reading each 4 KiB page via dd and indexing with od.
  // Offsets inside the 3-page (12288-byte) slice:
  //   0x080c (2060): 2 dwords -> +0x080c, +0x0810
  //   0x1820 (6176): 2 dwords -> +0x1820, +0x1824
  //   0x288c (10380): 25 dwords (0x288c..0x28ec inclusive = 100 bytes)
  // Using a single temp file per channel or piped subshell with exact offsets via od -j:
  const lines = [
    'set -e',
    'tmp=$(mktemp)',
    'trap "rm -f $tmp" EXIT',
  ];
  for (const ch of channelBases) {
    const page0 = ch.addr >> 12n;
    lines.push(`sudo dd if=/dev/mem bs=4096 skip=${page0} count=3 status=none > "$tmp"`);
    lines.push(
      `a=$(od -An -tx4 -j2060 -N8 -v "$tmp")`,
    );
    lines.push(
      `b=$(od -An -tx4 -j6176 -N8 -v "$tmp")`,
    );
    lines.push(
      `c=$(od -An -tx4 -j10380 -N100 -v "$tmp")`,
    );
    lines.push(`printf "CH %s %s\\n" "${ch.key}" "$(printf "%s %s %s" "$a" "$b" "$c" | tr '\\n' ' ')"`);
  }
  return lines.join('\n');
}

export function parseExactChannelDump(wordsHex: string[]): ChannelRawRegisters {
  // wordsHex contains:
  //   [0]  0x080c, [1]  0x0810
  //   [2]  0x1820, [3]  0x1824
  //   [4]  0x288c, [5]  0x2890, ..., [10] 0x28a4, [11] 0x28a8, [12] 0x28ac, [13] 0x28b0, [14] 0x28b4,
  //   [15] 0x28b8, [16] 0x28bc, [17] 0x28c0, [18] 0x28c4, [19] 0x28c8, [20] 0x28cc,
  //   [27] 0x28e8, [28] 0x28ec
  if (wordsHex.length < 29) {
    throw new Error(`Expected 29 register dwords, got ${wordsHex.length}`);
  }
  const w = wordsHex.map((h) => parseInt(h, 16) >>> 0);
  const at28 = (off: number) => w[4 + ((off - 0x288c) >>> 2)];
  return {
    dimmMtr0: w[0],
    dimmMtr1: w[1],
    tcrftp: w[2],
    tcsrftp: w[3],
    tcrap: at28(0x288c),
    tTurnaroundSg: at28(0x28a4),
    tTurnaroundSr: at28(0x28a8),
    tTurnaroundDr: at28(0x28ac),
    tTurnaroundDs: at28(0x28b0),
    tTurnaroundDd: at28(0x28b4),
    tRcd: at28(0x28b8),
    tRrdFaw: at28(0x28bc),
    tClCwl: at28(0x28c0),
    tRtpWr: at28(0x28c4),
    tRpRcRas: at28(0x28c8),
    tRdWrPre: at28(0x28cc),
    tPowerDown: at28(0x28e8),
    tTimingMode: at28(0x28ec),
  };
}

export async function collectLiveTimings(
  cfg: LabConfig,
  opts: { local?: boolean; includeEmpty?: boolean } = {},
): Promise<TimingsReport> {
  const pciOut = await runHostShellOrThrow(cfg, buildDiscoveryScript(), { local: opts.local });
  const sadDevs: Array<{ addr: string; bytes: Uint8Array }> = [];
  const pcuDevs: Array<{ addr: string; bytes: Uint8Array }> = [];

  for (const line of pciOut.split('\n')) {
    const trimmed = line.trim();
    if (!trimmed.startsWith('PCI ')) continue;
    const [, devId, addr, hex] = trimmed.split(/\s+/);
    if (!hex) continue;
    const bytes = hexToBytes(hex);
    if (devId === '0x3451') sadDevs.push({ addr, bytes });
    else if (devId === '0x3459') pcuDevs.push({ addr, bytes });
  }

  sadDevs.sort((a, b) => a.addr.localeCompare(b.addr));
  pcuDevs.sort((a, b) => a.addr.localeCompare(b.addr));

  if (sadDevs.length === 0) {
    throw new Error('No Ice Lake-SP SAD PCI devices (8086:3451) found on host');
  }

  const sads = sadDevs.map((d, idx) => parseSadPciConfig(idx, d.addr, d.bytes));
  const pcus = pcuDevs.map((d, idx) => parsePcuPciConfig(idx, d.addr, d.bytes));

  const targets: Array<{ key: string; socket: number; imc: number; channel: number; addr: bigint }> = [];
  for (const sad of sads) {
    for (let imc = 0; imc < sad.imcBases.length; imc++) {
      for (let ch = 0; ch < CHANNELS_PER_IMC; ch++) {
        const addr = sad.imcBases[imc] + BigInt(CHANNEL_BASE_OFFSET + ch * CHANNEL_STRIDE);
        targets.push({ key: `${sad.socket}:${imc}:${ch}`, socket: sad.socket, imc, channel: ch, addr });
      }
    }
  }

  const mmioOut = await runHostShellOrThrow(cfg, buildExactMmioScript(targets), { local: opts.local });
  const rawByKey = new Map<string, ChannelRawRegisters>();
  for (const line of mmioOut.split('\n')) {
    const trimmed = line.trim();
    if (!trimmed.startsWith('CH ')) continue;
    const parts = trimmed.split(/\s+/);
    const key = parts[1];
    const words = parts.slice(2);
    rawByKey.set(key, parseExactChannelDump(words));
  }

  const sockets = sads.map((sad) => {
    const clock = pcus[sad.socket] ?? null;
    const tckNs = clock ? clock.tckNs : null;
    const channels: DecodedChannelTimings[] = [];
    for (const t of targets.filter((x) => x.socket === sad.socket)) {
      const raw = rawByKey.get(t.key);
      if (!raw) continue;
      const decoded = decodeChannelTimings(t.socket, t.imc, t.channel, t.addr, raw, tckNs);
      if (decoded.populated || opts.includeEmpty) {
        channels.push(decoded);
      }
    }
    return {
      socket: sad.socket,
      sadPci: sad.pciAddr,
      mmioBase: `0x${sad.mmioBase.toString(16)}`,
      clock,
      channels,
    };
  });

  return { sockets };
}

export function formatTimingsReport(report: TimingsReport, opts: { raw?: boolean } = {}): string {
  const lines: string[] = [];
  for (const sock of report.sockets) {
    const clk = sock.clock
      ? `DDR4-${sock.clock.ddrMts} (${sock.clock.ddrClockMHz} MHz, tCK=${sock.clock.tckNs} ns, ratio=${sock.clock.ratio}x${sock.clock.refclkMHz})`
      : 'clock=unknown';
    lines.push(`Socket ${sock.socket} [SAD ${sock.sadPci} MMIO ${sock.mmioBase}] — ${clk}`);
    if (sock.channels.length === 0) {
      lines.push('  (no populated channels)');
      continue;
    }
    for (const ch of sock.channels) {
      const dimmDesc = ch.dimms
        .filter((d) => d.populated)
        .map((d) => `DIMM${d.slot}:${d.ranks}R`)
        .join(', ') || 'empty';
      const p = ch.primary;
      const r = ch.refresh;
      const s = ch.secondary;
      const t = ch.turnarounds;
      const trfcStr = r.tRFC_ns !== null ? `${r.tRFC} (${r.tRFC_ns} ns)` : `${r.tRFC}`;
      const trefiStr = r.tREFI_us !== null ? `${r.tREFI} (${r.tREFI_us} us)` : `${r.tREFI}`;
      lines.push(`  IMC${ch.imc} CH${ch.channel} [${ch.mmioBase}] (${dimmDesc})`);
      lines.push(
        `    Primary:   ${p.tCL}-${p.tRCD_RD}/${p.tRCD_WR}-${p.tRP}-${p.tRAS}  CR=${ch.commandRate}  tRC=${p.tRC}  tCWL=${p.tCWL}`,
      );
      lines.push(`    Refresh:   tRFC=${trfcStr}  tREFI=${trefiStr}`);
      lines.push(
        `    Secondary: tWR=${s.tWR}  tRTP=${s.tRTP}  tRRD_S=${s.tRRD_S}  tRRD_L=${s.tRRD_L}  tFAW=${s.tFAW}  tWTR_S=${s.tWTR_S}  tWTR_L=${s.tWTR_L}  tCCD_S=${s.tCCD_S}  tCCD_L=${s.tCCD_L}`,
      );
      lines.push(
        `    PowerDown: tCKE=${s.tCKE}  tXP=${s.tXP}  tPRPDEN=${s.tPRPDEN}  tRDPDEN=${s.tRDPDEN}  tWRPDEN=${s.tWRPDEN}  tRDPRE=${s.tRDPRE}  tWRPRE=${s.tWRPRE}  tWRAP=${s.tWRAP}`,
      );
      lines.push(
        `    TurnSG/SR: RRSG=${t.sameBankGroup.tRRSG} WWSG=${t.sameBankGroup.tWWSG} RWSG=${t.sameBankGroup.tRWSG} WRSG=${t.sameBankGroup.tWRSG} | RRSR=${t.sameRank.tRRSR} WWSR=${t.sameRank.tWWSR} RWSR=${t.sameRank.tRWSR} WRSR=${t.sameRank.tWRSR}`,
      );
      lines.push(
        `    TurnDR/DD: RRDR=${t.diffRank.tRRDR} WWDR=${t.diffRank.tWWDR} RWDR=${t.diffRank.tRWDR} WRDR=${t.diffRank.tWRDR} | RRDD=${t.diffDimm.tRRDD} WWDD=${t.diffDimm.tWWDD} RWDD=${t.diffDimm.tRWDD} WRDD=${t.diffDimm.tWRDD}`,
      );
      if (opts.raw) {
        const rawPairs = Object.entries(ch.raw).map(([k, v]) => `${k}=${v}`).join(' ');
        lines.push(`    Raw:       ${rawPairs}`);
      }
    }
  }
  return lines.join('\n');
}

function usage(): string {
  return [
    'Usage: deno task lab:timings [options]',
    '',
    'Read live Ice Lake-SP IMC memory frequency and timings via PCI + /dev/mem.',
    '',
    'Options:',
    '  --config <path>   Path to local lab-hosts YAML file',
    '  --profile <name>  Load docs/lab-hosts.local-<name>.yaml',
    '  --local           Read locally with sudo instead of SSH to host',
    '  --all             Include unpopulated IMC channels',
    '  --raw             Show raw hex IMC MMIO registers in text output',
    '  --json            Emit full structured JSON report',
    '  -h, --help        Show this help',
  ].join('\n');
}

async function main(): Promise<void> {
  const args = parseArgs(Deno.args, {
    string: ['config', 'profile'],
    boolean: ['local', 'all', 'raw', 'json', 'help'],
    alias: { h: 'help' },
  });
  if (args.help) {
    console.log(usage());
    return;
  }
  const cfg: LabConfig = args.local ? {} : await loadLabConfig(args.config, args.profile);
  const report = await collectLiveTimings(cfg, { local: args.local, includeEmpty: args.all });
  if (args.json) {
    console.log(JSON.stringify(report, null, 2));
  } else {
    console.log(formatTimingsReport(report, { raw: args.raw }));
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
