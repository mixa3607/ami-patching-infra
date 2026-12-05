// Rewrite a clang/lld-link IA32 PE/COFF image into EDK2 GenFw flat layout
// (PointerToRawData == VirtualAddress, BSS spans materialized as zero bytes)
// so UEFITool OE / UEFIReplace can rebase the XIP PEI PE32 section cleanly.

function roundUp(value: number, alignment: number): number {
  return (value + alignment - 1) & ~(alignment - 1);
}

export function genfwFixupIa32(input: Uint8Array): Uint8Array {
  if (input.length < 0x40 || input[0] !== 0x4d || input[1] !== 0x5a) {
    throw new Error('genfwFixupIa32: input is not a valid MZ/PE image');
  }
  const view = new DataView(input.buffer, input.byteOffset, input.byteLength);
  const eLfanew = view.getUint32(0x3c, true);
  if (eLfanew + 24 > input.length) {
    throw new Error('genfwFixupIa32: truncated PE header');
  }
  if (
    input[eLfanew] !== 0x50 || input[eLfanew + 1] !== 0x45 ||
    input[eLfanew + 2] !== 0 || input[eLfanew + 3] !== 0
  ) {
    throw new Error('genfwFixupIa32: missing PE signature');
  }

  const pe = eLfanew + 4;
  const machine = view.getUint16(pe, true);
  if (machine !== 0x14c) {
    throw new Error(`genfwFixupIa32: expected IA32 machine (0x14c), got 0x${machine.toString(16)}`);
  }
  const numSections = view.getUint16(pe + 2, true);
  const sizeOpt = view.getUint16(pe + 16, true);
  const opt = pe + 20;
  const optMagic = view.getUint16(opt, true);
  if (optMagic !== 0x10b) {
    throw new Error(`genfwFixupIa32: expected PE32 optional header (0x10b), got 0x${optMagic.toString(16)}`);
  }

  const sectionTable = opt + sizeOpt;
  const sizeOfHeaders = view.getUint32(opt + 0x3c, true);

  interface SectionInfo {
    vsize: number;
    vaddr: number;
    span: number;
    oldRptr: number;
    oldRsize: number;
  }

  const sections: SectionInfo[] = [];
  let sizeOfImage = sizeOfHeaders;

  for (let i = 0; i < numSections; i++) {
    const s = sectionTable + i * 40;
    const vsize = view.getUint32(s + 8, true);
    const vaddr = view.getUint32(s + 12, true);
    const oldRsize = view.getUint32(s + 16, true);
    const oldRptr = view.getUint32(s + 20, true);
    const span = roundUp(Math.max(vsize, oldRsize), 0x20);
    sections.push({ vsize, vaddr, span, oldRptr, oldRsize });
    if (vaddr + span > sizeOfImage) {
      sizeOfImage = vaddr + span;
    }
  }

  const out = new Uint8Array(sizeOfImage);
  out.set(input.subarray(0, Math.min(sizeOfHeaders, input.length)), 0);

  for (const sec of sections) {
    if (sec.oldRptr < input.length && sec.oldRsize > 0) {
      const avail = Math.min(sec.oldRsize, sec.span, input.length - sec.oldRptr);
      out.set(input.subarray(sec.oldRptr, sec.oldRptr + avail), sec.vaddr);
    }
  }

  const outView = new DataView(out.buffer);
  outView.setUint32(opt + 0x38, sizeOfImage, true); // SizeOfImage
  outView.setUint32(opt + 0x3c, sizeOfHeaders, true); // SizeOfHeaders
  for (let i = 0; i < numSections; i++) {
    const s = sectionTable + i * 40;
    const sec = sections[i];
    outView.setUint32(s + 8, sec.vsize, true); // VirtualSize
    outView.setUint32(s + 12, sec.vaddr, true); // VirtualAddress
    outView.setUint32(s + 16, sec.span, true); // SizeOfRawData
    outView.setUint32(s + 20, sec.vaddr, true); // PointerToRawData == VirtualAddress
  }

  return out;
}
