import { assertEquals, assertThrows } from '@std/assert';
import { dirname, fromFileUrl, resolve } from '@std/path';
import { loadMegaracProfile, parseMacFromText, parseReleaseDigits, renderFirmwareInfo } from './profile.ts';

const repoRoot = resolve(dirname(fromFileUrl(import.meta.url)), '../../..');

Deno.test('loads real MegaRAC SP profile and renders exact 157-byte firmware-info', async () => {
  const profile = await loadMegaracProfile(resolve(repoRoot, 'firmware/megaracsp-bmc/profile.yaml'));
  const info = renderFirmwareInfo(profile.firmwareInfo, '03');
  assertEquals(info.length, 157);
  const text = new TextDecoder().decode(info);
  assertEquals(
    text,
    'FW_VERSION=2.02.76714\n' +
      'FW_DATE=Aug 8 2022\n' +
      'FW_BUILDTIME=MOD N1 VER03\n' +
      'FW_DESC=RR10 AST2500 MOD N1 VER 03\n' +
      'FW_PRODUCTID=1\n' +
      'FW_RELEASEID=RR9\n' +
      'FW_CODEBASEVERSION=3.X\n',
  );
});

Deno.test('validates MAC addresses and rejects invalid formats', () => {
  assertEquals(parseMacFromText('# comment\nDE:AD:BE:EF:00:01\n', 'test'), 'DE:AD:BE:EF:00:01');
  assertThrows(() => parseMacFromText('not-a-mac\n', 'test'), Error, 'No valid MAC address');
});

Deno.test('requires exactly two digits for release version', () => {
  assertEquals(parseReleaseDigits('03\n'), '03');
  assertThrows(() => parseReleaseDigits('3'), Error, 'exactly two digits');
  assertThrows(() => parseReleaseDigits('100'), Error, 'exactly two digits');
});
