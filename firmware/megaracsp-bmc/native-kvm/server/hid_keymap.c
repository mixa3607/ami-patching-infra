#include "hid_keymap.h"

#include <string.h>

uint8_t hid_keysym_to_usage(uint32_t keysym, uint8_t *modifier)
{
	static const uint8_t punctuation[128] = {
		[' '] = 0x2c, ['-'] = 0x2d, ['_'] = 0x2d, ['='] = 0x2e, ['+'] = 0x2e,
		['['] = 0x2f, ['{'] = 0x2f, [']'] = 0x30, ['}'] = 0x30, ['\\'] = 0x31,
		['|'] = 0x31, [';'] = 0x33, [':'] = 0x33, ['\''] = 0x34, ['"'] = 0x34,
		['`'] = 0x35, ['~'] = 0x35, [','] = 0x36, ['<'] = 0x36, ['.'] = 0x37,
		['>'] = 0x37, ['/'] = 0x38, ['?'] = 0x38, ['!'] = 0x1e, ['@'] = 0x1f,
		['#'] = 0x20, ['$'] = 0x21, ['%'] = 0x22, ['^'] = 0x23, ['&'] = 0x24,
		['*'] = 0x25, ['('] = 0x26, [')'] = 0x27
	};
	*modifier = 0;
	if ((keysym >= 'a' && keysym <= 'z') || (keysym >= 'A' && keysym <= 'Z'))
		return (uint8_t)(4 + ((keysym | 0x20U) - 'a'));
	if (keysym >= '1' && keysym <= '9')
		return (uint8_t)(0x1e + keysym - '1');
	if (keysym == '0')
		return 0x27;
	if (keysym < 128 && punctuation[keysym] != 0)
		return punctuation[keysym];
	switch (keysym) {
	case 0xff0d: return 0x28; case 0xff1b: return 0x29; case 0xff08: return 0x2a;
	case 0xff09: return 0x2b; case 0xffff: return 0x4c; case 0xff50: return 0x4a;
	case 0xff51: return 0x50; case 0xff52: return 0x52; case 0xff53: return 0x4f;
	case 0xff54: return 0x51; case 0xff55: return 0x4b; case 0xff56: return 0x4e;
	case 0xff57: return 0x4d; case 0xff63: return 0x49; case 0xff13: return 0x48;
	case 0xff14: return 0x47; case 0xff7f: return 0x53; case 0xffe5: return 0x39;
	case 0xffe1: *modifier = 0x02; return 0; case 0xffe2: *modifier = 0x20; return 0;
	case 0xffe3: *modifier = 0x01; return 0; case 0xffe4: *modifier = 0x10; return 0;
	case 0xffe7: *modifier = 0x08; return 0; case 0xffe8: *modifier = 0x80; return 0;
	case 0xffe9: *modifier = 0x04; return 0; case 0xffea: *modifier = 0x40; return 0;
	case 0xff8d: return 0x58; case 0xffaa: return 0x55; case 0xffab: return 0x57;
	case 0xffad: return 0x56; case 0xffaf: return 0x54; case 0xffae: return 0x63;
	case 0xffb0: return 0x62; case 0xffb1: return 0x59; case 0xffb2: return 0x5a;
	case 0xffb3: return 0x5b; case 0xffb4: return 0x5c; case 0xffb5: return 0x5d;
	case 0xffb6: return 0x5e; case 0xffb7: return 0x5f; case 0xffb8: return 0x60;
	case 0xffb9: return 0x61;
	default:
		if (keysym >= 0xffbe && keysym <= 0xffc9)
			return (uint8_t)(0x3a + keysym - 0xffbe);
		return 0;
	}
}

uint8_t hid_ascii_to_usage(uint8_t character, uint8_t *modifier)
{
	static const char shifted[] = "!@#$%^&*()_+{}|:\"~<>?";
	uint8_t usage;
	if (character == '\r' || character == '\n') {
		*modifier = 0;
		return 0x28;
	}
	if (character == '\t') {
		*modifier = 0;
		return 0x2b;
	}
	usage = hid_keysym_to_usage(character, modifier);
	if (usage == 0)
		return 0;
	if ((character >= 'A' && character <= 'Z') || strchr(shifted, character) != NULL)
		*modifier = 0x02;
	return usage;
}
