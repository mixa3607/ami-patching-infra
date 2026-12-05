import { assertEquals } from '@std/assert';
import {
  type ChannelRawRegisters,
  decodeChannelTimings,
  parseExactChannelDump,
  parsePcuPciConfig,
  parseSadPciConfig,
} from './timings.ts';

function makePciConfig(entries: Record<number, number>): Uint8Array {
  const buf = new Uint8Array(256);
  const view = new DataView(buf.buffer);
  for (const [offset, val] of Object.entries(entries)) {
    view.setUint32(Number(offset), val >>> 0, true);
  }
  return buf;
}

Deno.test('parseSadPciConfig decodes Ice Lake-SP MMIO_BASE and IMC0..3 BARs', () => {
  // Socket 0 captured from live IMB760: MMIO_BASE=0xc6000000, IMC0..3=+0x100000..+0x280000
  const cfg = makePciConfig({
    0xd0: 0x0000018c, // (0x18c << 23) = 0xc6000000
    0xd8: 0x00000100, // +0x100000
    0xdc: 0x00000180, // +0x180000
    0xe0: 0x00000200, // +0x200000
    0xe4: 0x00000280, // +0x280000
  });
  const sad = parseSadPciConfig(0, '0000:7e:00.1', cfg);
  assertEquals(sad.mmioBase, 0xc6000000n);
  assertEquals(sad.imcBases, [0xc6100000n, 0xc6180000n, 0xc6200000n, 0xc6280000n]);
});

Deno.test('parsePcuPciConfig decodes 133.33 MHz and 100 MHz refclk DDR speeds', () => {
  // DDR4-2133: ratio=16, refclk=0 (133.33 MHz)
  const cfg2133 = makePciConfig({ 0x98: 0x10, 0xdc: 0x10 });
  const clk2133 = parsePcuPciConfig(0, '0000:7f:1e.1', cfg2133);
  assertEquals(clk2133.ratio, 16);
  assertEquals(clk2133.ddrMts, 2133);
  assertEquals(clk2133.ddrClockMHz, 1066.67);
  assertEquals(clk2133.tckNs, 0.9375);

  // DDR4-2000: +0x98 = 0x114 (ratio=20, refclk=1 = 100 MHz), +0xdc still 0x10 (live captured IMB760!)
  const cfg2000 = makePciConfig({ 0x98: 0x114, 0xdc: 0x10 });
  const clk2000 = parsePcuPciConfig(0, '0000:7f:1e.1', cfg2000);
  assertEquals(clk2000.ratio, 20);
  assertEquals(clk2000.refclkMHz, 100);
  assertEquals(clk2000.ddrMts, 2000);
  assertEquals(clk2000.ddrClockMHz, 1000);
  assertEquals(clk2000.tckNs, 1);

  // DDR4-3200: ratio=32, refclk=1 (100 MHz)
  const cfg3200 = makePciConfig({ 0x98: 0x120, 0xdc: 0x120 });
  const clk3200 = parsePcuPciConfig(0, '0000:7f:1e.1', cfg3200);
  assertEquals(clk3200.ratio, 32);
  assertEquals(clk3200.refclkMHz, 100);
  assertEquals(clk3200.ddrMts, 3200);
  assertEquals(clk3200.ddrClockMHz, 1600);
  assertEquals(clk3200.tckNs, 0.625);
});

Deno.test('decodeChannelTimings matches live IMB760 DDR4-2133P 15-15-15-36 JEDEC timings', () => {
  // Captured live from IMB760 S0_IMC0_CH1 (2Rx4 DDR4-2133P 16 GiB, 4Gb dies)
  const regs: ChannelRawRegisters = {
    dimmMtr0: 0x000c9050,
    dimmMtr1: 0x000f0000,
    tcrftp: 0x168b2080,
    tcsrftp: 0xc2006300,
    tcrap: 0x00000009,
    tTurnaroundSg: 0x180b0404,
    tTurnaroundSr: 0x140b0202,
    tTurnaroundDr: 0x040c0605,
    tTurnaroundDs: 0x040c0605,
    tTurnaroundDd: 0x09140809,
    tRcd: 0x00000f0f,
    tRrdFaw: 0x000e0402,
    tClCwl: 0x000e000f,
    tRtpWr: 0x00001008,
    tRpRcRas: 0x2400320f,
    tRdWrPre: 0x00223117,
    tPowerDown: 0x26071422,
    tTimingMode: 0x00000020,
  };

  const decoded = decodeChannelTimings(0, 0, 1, 0xc6124000n, regs, 0.9375);
  assertEquals(decoded.populated, true);
  assertEquals(decoded.dimms[0].populated, true);
  assertEquals(decoded.dimms[0].ranks, 2);
  assertEquals(decoded.dimms[1].populated, false);
  assertEquals(decoded.commandRate, '1N');

  assertEquals(decoded.primary, {
    tCL: 15,
    tRCD_RD: 15,
    tRCD_WR: 15,
    tRP: 15,
    tRAS: 36,
    tRC: 50,
    tCWL: 14,
  });

  assertEquals(decoded.refresh, {
    tRFC: 278,
    tRFC_ns: 260.6,
    tREFI: 8320,
    tREFI_us: 7.8,
  });

  assertEquals(decoded.secondary, {
    tWR: 16,
    tRTP: 8,
    tRRD_S: 4,
    tRRD_L: 6,
    tFAW: 16,
    tWTR_L: 8,
    tWTR_S: 4,
    tCCD_L: 6,
    tCCD_S: 4,
    tCKE: 6,
    tXP: 7,
    tPRPDEN: 2,
    tRDPDEN: 20,
    tWRPDEN: 34,
    tRDPRE: 23,
    tWRPRE: 34,
    tWRAP: 49,
  });

  assertEquals(decoded.turnarounds.sameBankGroup, { tRRSG: 6, tWWSG: 6, tRWSG: 13, tWRSG: 26 });
  assertEquals(decoded.turnarounds.sameRank, { tRRSR: 4, tWWSR: 4, tRWSR: 13, tWRSR: 22 });
  assertEquals(decoded.turnarounds.diffRank, { tRRDR: 7, tWWDR: 8, tRWDR: 14, tWRDR: 6 });
  assertEquals(decoded.turnarounds.diffDimm, { tRRDD: 11, tWWDD: 10, tRWDD: 22, tWRDD: 11 });
});

Deno.test('decodeChannelTimings decodes 2N and 3N command rate', () => {
  const base: ChannelRawRegisters = {
    dimmMtr0: 0x00008000,
    dimmMtr1: 0,
    tcrftp: 0,
    tcsrftp: 0,
    tcrap: 0,
    tTurnaroundSg: 0,
    tTurnaroundSr: 0,
    tTurnaroundDr: 0,
    tTurnaroundDs: 0,
    tTurnaroundDd: 0,
    tRcd: 0,
    tRrdFaw: 0,
    tClCwl: 0,
    tRtpWr: 0,
    tRpRcRas: 0,
    tRdWrPre: 0,
    tPowerDown: 0,
    tTimingMode: 1 << 9,
  };
  assertEquals(decodeChannelTimings(0, 0, 0, 0n, base, null).commandRate, '2N');
  assertEquals(decodeChannelTimings(0, 0, 0, 0n, { ...base, tTimingMode: 2 << 9 }, null).commandRate, '3N');
});

Deno.test('parseExactChannelDump indexes 29 dwords cleanly', () => {
  const words = new Array<string>(29).fill('00000000');
  words[0] = '000c9050'; // 0x080c
  words[2] = '168b2080'; // 0x1820
  words[4 + ((0x28c0 - 0x288c) >>> 2)] = '000e000f';
  words[4 + ((0x28ec - 0x288c) >>> 2)] = '00000220';
  const parsed = parseExactChannelDump(words);
  assertEquals(parsed.dimmMtr0, 0x000c9050);
  assertEquals(parsed.tcrftp, 0x168b2080);
  assertEquals(parsed.tClCwl, 0x000e000f);
  assertEquals(parsed.tTimingMode, 0x00000220);
});
