import { assertEquals } from '@std/assert';
import { genfwFixupIa32 } from './genfw-fixup.ts';

Deno.test('genfwFixupIa32 flattens IA32 PE32 sections to PointerToRawData == VirtualAddress', () => {
  // Construct minimal IA32 PE32 image with 2 sections (.text at raw 0x200 -> rva 0x1000, .rdata at raw 0x400 -> rva 0x2000)
  const buf = new Uint8Array(0x600);
  const view = new DataView(buf.buffer);
  buf[0] = 0x4d;
  buf[1] = 0x5a;
  view.setUint32(0x3c, 0x80, true); // e_lfanew
  buf[0x80] = 0x50;
  buf[0x81] = 0x45;
  const pe = 0x84;
  view.setUint16(pe, 0x14c, true); // IMAGE_FILE_MACHINE_I386
  view.setUint16(pe + 2, 2, true); // NumberOfSections
  view.setUint16(pe + 16, 0xe0, true); // SizeOfOptionalHeader
  const opt = pe + 20;
  view.setUint16(opt, 0x10b, true); // PE32
  view.setUint32(opt + 0x38, 0x3000, true); // SizeOfImage
  view.setUint32(opt + 0x3c, 0x200, true); // SizeOfHeaders

  const secTable = opt + 0xe0;
  // Section 0 (.text): vsize=0x110, vaddr=0x1000, rsize=0x200, rptr=0x200
  view.setUint32(secTable + 8, 0x110, true);
  view.setUint32(secTable + 12, 0x1000, true);
  view.setUint32(secTable + 16, 0x200, true);
  view.setUint32(secTable + 20, 0x200, true);
  buf[0x200] = 0xc3; // ret

  // Section 1 (.rdata): vsize=0x40, vaddr=0x2000, rsize=0x40, rptr=0x400
  view.setUint32(secTable + 40 + 8, 0x40, true);
  view.setUint32(secTable + 40 + 12, 0x2000, true);
  view.setUint32(secTable + 40 + 16, 0x40, true);
  view.setUint32(secTable + 40 + 20, 0x400, true);
  buf[0x400] = 0x42;

  const flat = genfwFixupIa32(buf);
  const flatView = new DataView(flat.buffer);
  assertEquals(flat.length, 0x2040);
  assertEquals(flatView.getUint32(opt + 0x38, true), 0x2040);
  assertEquals(flatView.getUint32(secTable + 20, true), 0x1000);
  assertEquals(flatView.getUint32(secTable + 40 + 20, true), 0x2000);
  assertEquals(flat[0x1000], 0xc3);
  assertEquals(flat[0x2000], 0x42);
});
