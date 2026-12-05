import { assertEquals, assertThrows } from '@std/assert';
import { buildFat32Image } from './fat32.ts';

Deno.test('buildFat32Image produces valid MBR + FAT32 boot sector and file data', () => {
  const payload = new TextEncoder().encode('echo hello world\r\n');
  const img = buildFat32Image([
    { name: 'STARTUP.NSH', data: payload },
    { name: 'BIOS.ROM', data: new Uint8Array(4096).fill(0x5a) },
  ]);

  const view = new DataView(img.buffer);
  // MBR boot signature & partition 1 (type 0x0c at LBA 2048)
  assertEquals(img[510], 0x55);
  assertEquals(img[511], 0xaa);
  assertEquals(img[446 + 4], 0x0c);
  assertEquals(view.getUint32(446 + 8, true), 2048);

  // BPB at LBA 2048
  const bpb = 2048 * 512;
  assertEquals(new TextDecoder().decode(img.subarray(bpb + 82, bpb + 90)), 'FAT32   ');
  assertEquals(img[bpb + 510], 0x55);
  assertEquals(img[bpb + 511], 0xaa);

  // Locate root directory and verify STARTUP.NSH entry and content
  const rsvd = view.getUint16(bpb + 14, true);
  const numFats = img[bpb + 16];
  const fatSz = view.getUint32(bpb + 36, true);
  const dataOff = (2048 + rsvd + numFats * fatSz) * 512;
  // Entry 0 is volume label, entry 1 is STARTUP.NSH
  const entry1 = dataOff + 32;
  assertEquals(new TextDecoder().decode(img.subarray(entry1, entry1 + 11)), 'STARTUP NSH');
  assertEquals(view.getUint32(entry1 + 28, true), payload.length);
  const cl = (view.getUint16(entry1 + 20, true) << 16) | view.getUint16(entry1 + 26, true);
  const fileOff = dataOff + (cl - 2) * 512;
  assertEquals(img.subarray(fileOff, fileOff + payload.length), payload);

  assertThrows(() => buildFat32Image([{ name: 'toolongfilename.bin', data: new Uint8Array(1) }]));
});
