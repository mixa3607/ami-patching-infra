import { assertEquals, assertThrows } from '@std/assert';
import { labConfigSchema, spiFlasherSchema } from './config.ts';
import { EXPECTED_ROM_SIZE, FLASH_DESCRIPTOR_MAGIC, validateSpiRomImage } from './spi.ts';

Deno.test('spiFlasherSchema accepts configured ssh-imb760-spi block with defaults', () => {
  const parsed = spiFlasherSchema.parse({
    configured: true,
    provider: 'ssh-imb760-spi',
    ip: '192.168.1.135',
    ssh: { user: 'armbian' },
  });
  assertEquals(parsed.configured, true);
  if (parsed.configured) {
    assertEquals(parsed.command, 'imb760-spi');
    assertEquals(parsed.chip, 'W25Q256JV_Q');
    assertEquals(parsed.divisor, 6);
    assertEquals(parsed.power_off_wait_sec, 15);
    assertEquals(parsed.uart_log, '/var/log/imb760-com1.log');
    assertEquals(parsed.ssh.port, 22);
  }
});

Deno.test('spiFlasherSchema accepts unconfigured block in example config', () => {
  const parsed = labConfigSchema.parse({
    recovery: {
      spi_flasher: {
        configured: false,
        provider: 'ssh-imb760-spi',
      },
    },
  });
  assertEquals(parsed.recovery?.spi_flasher?.configured, false);
});

Deno.test('spiFlasherSchema rejects out-of-range divisor', () => {
  assertThrows(() =>
    spiFlasherSchema.parse({
      configured: true,
      provider: 'ssh-imb760-spi',
      ip: '192.168.1.135',
      ssh: { user: 'armbian' },
      divisor: 1,
    })
  );
});

Deno.test('validateSpiRomImage enforces 32 MiB size, IFD magic, and FIT pointer', () => {
  assertThrows(() => validateSpiRomImage(new Uint8Array(1024), 'short.rom'), Error, 'Invalid ROM size');

  const rom = new Uint8Array(EXPECTED_ROM_SIZE);
  assertThrows(() => validateSpiRomImage(rom, 'bad-ifd.rom'), Error, 'Invalid Intel Flash Descriptor');

  const view = new DataView(rom.buffer);
  view.setUint32(0x10, FLASH_DESCRIPTOR_MAGIC, true);
  assertThrows(() => validateSpiRomImage(rom, 'bad-fit.rom'), Error, 'FIT pointer');

  const fitOff = 0x01dd9b80;
  view.setUint32(0x01ffffc0, 0xfe000000 + fitOff, true);
  rom.set(new TextEncoder().encode('_FIT_   '), fitOff);

  validateSpiRomImage(rom, 'valid.rom');
});
