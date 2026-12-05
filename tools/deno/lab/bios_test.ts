import { assertEquals, assertThrows } from '@std/assert';
import {
  BSL_REQUEST_FLAG_AUTO_RESET,
  BSL_RESULT_FLAG_DID_RESET,
  bytesLEToGuid,
  decodeBslResult,
  decodeBslState,
  encodeBslRequest,
  encodeUintLE,
  encodeUtf16LE,
  guidToBytesLE,
  parseIfrJson,
  readUintLE,
} from './ifr.ts';

Deno.test('UEFI GUID little-endian roundtrip matches BiosStateLabBridge GUID', () => {
  const guid = '3f143cec-91e2-4b9a-90f3-ce93556a1d42';
  const bytes = guidToBytesLE(guid);
  assertEquals(Array.from(bytes.slice(0, 8)), [0xec, 0x3c, 0x14, 0x3f, 0xe2, 0x91, 0x9a, 0x4b]);
  assertEquals(bytesLEToGuid(bytes), guid);
});

Deno.test('encodeBslRequest encodes BSLREQ01 header with AUTO_RESET flag and UTF-16LE name', () => {
  const req = encodeBslRequest(
    [
      {
        name: 'Setup',
        guid: 'ec87d643-eba4-4bb5-a1e5-3f3e36b20da9',
        offset: 0xef,
        data: encodeUintLE(2, 1),
      },
    ],
    BSL_REQUEST_FLAG_AUTO_RESET,
  );
  const view = new DataView(req.buffer);
  assertEquals(new TextDecoder().decode(req.slice(0, 8)), 'BSLREQ01');
  assertEquals(view.getUint32(8, true), 1); // version
  assertEquals(view.getUint32(12, true), 1); // entry count
  assertEquals(view.getUint32(16, true), req.length); // total size
  assertEquals(view.getUint32(20, true), BSL_REQUEST_FLAG_AUTO_RESET);
  // Entry header starts at 24: 16B guid, 4B nameBytes(10), 4B offset(0xef), 4B dataBytes(1)
  assertEquals(bytesLEToGuid(req, 24), 'ec87d643-eba4-4bb5-a1e5-3f3e36b20da9');
  assertEquals(view.getUint32(24 + 16, true), 10);
  assertEquals(view.getUint32(24 + 20, true), 0xef);
  assertEquals(view.getUint32(24 + 24, true), 1);
  assertEquals(req[req.length - 1], 2);
});

Deno.test('decodeBslResult parses BSLRES01 with DID_RESET flag and entries', () => {
  const buf = new Uint8Array(32 + 12);
  buf.set(new TextEncoder().encode('BSLRES01'), 0);
  const view = new DataView(buf.buffer);
  view.setUint32(8, 1, true);
  view.setUint32(12, 1, true);
  view.setUint32(16, buf.length, true);
  view.setUint32(20, BSL_RESULT_FLAG_DID_RESET, true);
  view.setBigUint64(24, 0n, true);
  view.setUint32(32, 0, true);
  view.setBigUint64(36, 0n, true);

  const decoded = decodeBslResult(buf);
  assertEquals(decoded.didReset, true);
  assertEquals(decoded.overallStatus, 0n);
  assertEquals(decoded.entries, [{ requestIndex: 0, status: 0n }]);
});

Deno.test('decodeBslState parses BSLSTATE entries cleanly', () => {
  const name = encodeUtf16LE('Setup');
  const data = new Uint8Array([0x11, 0x22, 0x33, 0x44]);
  const total = 24 + 36 + name.length + data.length;
  const buf = new Uint8Array(total);
  buf.set(new TextEncoder().encode('BSLSTATE'), 0);
  const view = new DataView(buf.buffer);
  view.setUint32(8, 1, true);
  view.setUint32(12, 1, true);
  view.setUint32(16, total, true);
  buf.set(guidToBytesLE('ec87d643-eba4-4bb5-a1e5-3f3e36b20da9'), 24);
  view.setUint32(24 + 16, 7, true);
  view.setUint32(24 + 20, name.length, true);
  view.setUint32(24 + 24, data.length, true);
  view.setBigUint64(24 + 28, 0n, true);
  buf.set(name, 60);
  buf.set(data, 60 + name.length);

  const entries = decodeBslState(buf);
  assertEquals(entries.length, 1);
  assertEquals(entries[0].name, 'Setup');
  assertEquals(entries[0].guid, 'ec87d643-eba4-4bb5-a1e5-3f3e36b20da9');
  assertEquals(readUintLE(entries[0].data, 0, 2), 0x2211);
});

Deno.test('parseIfrJson extracts VarStoreEfi, OneOf options, and Numeric bounds', () => {
  const parsed = parseIfrJson('SocketSetup', {
    operations: [
      { depth: 0, opcode: 'FormSet', scope_start: true, fields: { title: { text: 'Socket Configuration' } } },
      {
        depth: 1,
        opcode: 'VarStoreEfi',
        fields: {
          varstore_id: 9,
          name: 'SocketMemoryConfig',
          guid: '98CF19ED-4109-4681-B79D-9196757C7824',
          size: 4096,
          attributes: 3,
        },
      },
      { depth: 1, opcode: 'Form', scope_start: true, fields: { form_id: 10, title: { text: 'Memory Timings' } } },
      {
        depth: 2,
        opcode: 'OneOf',
        scope_start: true,
        fields: {
          question_id: 100,
          varstore_id: 9,
          var_offset: 0xc8,
          prompt: { text: 'Halt on mem Training Error' },
          help: { text: 'Disable to continue boot' },
          min_max_step: { min: 0, max: 1, step: 0, size_bits: 8 },
        },
      },
      {
        depth: 3,
        opcode: 'OneOfOption',
        fields: { option: { text: 'Disable' }, value: { value: 0 }, default: false, mfg_default: false },
      },
      {
        depth: 3,
        opcode: 'OneOfOption',
        fields: { option: { text: 'Enable' }, value: { value: 1 }, default: true, mfg_default: true },
      },
      { depth: 2, opcode: 'End', fields: {} },
      {
        depth: 2,
        opcode: 'Numeric',
        scope_start: true,
        fields: {
          question_id: 101,
          varstore_id: 9,
          var_offset: 0x200,
          prompt: { text: 'tRFC' },
          help: { text: 'Refresh cycle time' },
          min_max_step: { min: 0, max: 1023, step: 1, size_bits: 16 },
        },
      },
      { depth: 3, opcode: 'Default', fields: { default_id: 0, value: { value: 0 } } },
      { depth: 2, opcode: 'End', fields: {} },
    ],
  });

  assertEquals(parsed.varStores.length, 1);
  assertEquals(parsed.questions.length, 2);
  assertEquals(parsed.questions[0].prompt, 'Halt on mem Training Error');
  assertEquals(parsed.questions[0].options.length, 2);
  assertEquals(parsed.questions[0].defaultValue, 1);
  assertEquals(parsed.questions[1].width, 2);
  assertEquals(parsed.questions[1].max, 1023);

  assertThrows(() => encodeUintLE(0x10000, 2));
});
