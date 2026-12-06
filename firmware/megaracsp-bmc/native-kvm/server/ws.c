#define _GNU_SOURCE
#include "ws.h"
#include "http_parse.h"
#include "util.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>

struct sha1_context {
	uint32_t state[5];
	uint64_t length;
	uint8_t block[64];
	size_t used;
};

static uint32_t rotate_left(uint32_t value, unsigned count)
{
	return (value << count) | (value >> (32U - count));
}

static void sha1_transform(struct sha1_context *context, const uint8_t block[64])
{
	uint32_t words[80];
	uint32_t a, b, c, d, e;
	unsigned i;
	for (i = 0; i < 16; ++i)
		words[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) |
			((uint32_t)block[i * 4 + 2] << 8) | block[i * 4 + 3];
	for (; i < 80; ++i)
		words[i] = rotate_left(words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16], 1);
	a = context->state[0]; b = context->state[1]; c = context->state[2];
	d = context->state[3]; e = context->state[4];
	for (i = 0; i < 80; ++i) {
		uint32_t function;
		uint32_t constant;
		uint32_t temporary;
		if (i < 20) { function = (b & c) | ((~b) & d); constant = 0x5a827999U; }
		else if (i < 40) { function = b ^ c ^ d; constant = 0x6ed9eba1U; }
		else if (i < 60) { function = (b & c) | (b & d) | (c & d); constant = 0x8f1bbcdcU; }
		else { function = b ^ c ^ d; constant = 0xca62c1d6U; }
		temporary = rotate_left(a, 5) + function + e + constant + words[i];
		e = d; d = c; c = rotate_left(b, 30); b = a; a = temporary;
	}
	context->state[0] += a; context->state[1] += b; context->state[2] += c;
	context->state[3] += d; context->state[4] += e;
}

static void sha1_update(struct sha1_context *context, const void *input, size_t length)
{
	const uint8_t *bytes = input;
	context->length += (uint64_t)length * 8U;
	while (length != 0) {
		size_t count = sizeof(context->block) - context->used;
		if (count > length)
			count = length;
		memcpy(context->block + context->used, bytes, count);
		context->used += count;
		bytes += count;
		length -= count;
		if (context->used == sizeof(context->block)) {
			sha1_transform(context, context->block);
			context->used = 0;
		}
	}
}

void sha1_digest(const void *input, size_t length, uint8_t digest[20])
{
	struct sha1_context context = {
		.state = {0x67452301U, 0xefcdab89U, 0x98badcfeU, 0x10325476U, 0xc3d2e1f0U}
	};
	uint64_t bit_length;
	unsigned i;
	sha1_update(&context, input, length);
	bit_length = context.length;
	context.block[context.used++] = 0x80;
	if (context.used > 56) {
		memset(context.block + context.used, 0, sizeof(context.block) - context.used);
		sha1_transform(&context, context.block);
		context.used = 0;
	}
	memset(context.block + context.used, 0, 56 - context.used);
	for (i = 0; i < 8; ++i)
		context.block[63 - i] = (uint8_t)(bit_length >> (i * 8));
	sha1_transform(&context, context.block);
	for (i = 0; i < 20; ++i)
		digest[i] = (uint8_t)(context.state[i / 4] >> (24 - (i % 4) * 8));
}

void base64_encode(const uint8_t *input, size_t length, char *output)
{
	static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i;
	size_t out = 0;
	for (i = 0; i < length; i += 3) {
		uint32_t value = (uint32_t)input[i] << 16;
		value |= i + 1 < length ? (uint32_t)input[i + 1] << 8 : 0;
		value |= i + 2 < length ? input[i + 2] : 0;
		output[out++] = alphabet[(value >> 18) & 63];
		output[out++] = alphabet[(value >> 12) & 63];
		output[out++] = i + 1 < length ? alphabet[(value >> 6) & 63] : '=';
		output[out++] = i + 2 < length ? alphabet[value & 63] : '=';
	}
	output[out] = '\0';
}

bool ws_header_has_token(const char *value, const char *wanted)
{
	while (*value != '\0') {
		const char *end;
		while (*value == ' ' || *value == '\t' || *value == ',')
			value++;
		end = strchr(value, ',');
		if (end == NULL)
			end = value + strlen(value);
		while (end > value && (end[-1] == ' ' || end[-1] == '\t'))
			end--;
		if ((size_t)(end - value) == strlen(wanted) && strncasecmp(value, wanted, strlen(wanted)) == 0)
			return true;
		value = *end == ',' ? end + 1 : end;
	}
	return false;
}

bool ws_key_valid(const char *key)
{
	static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	size_t i;
	const char *last;
	if (strlen(key) != 24 || key[22] != '=' || key[23] != '=')
		return false;
	for (i = 0; i < 22; ++i)
		if (strchr(alphabet, key[i]) == NULL)
			return false;
	last = strchr(alphabet, key[21]);
	return last != NULL && ((unsigned)(last - alphabet) & 15U) == 0;
}

int ws_handshake(int fd, const char *headers)
{
	static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	char upgrade[64], connection[128], version[16], key[128], combined[192], accept[32];
	uint8_t digest[20];
	char response[256];
	int length;
	if (http_header_value(headers, "Upgrade", upgrade, sizeof(upgrade)) < 0 ||
	    http_header_value(headers, "Connection", connection, sizeof(connection)) < 0 ||
	    http_header_value(headers, "Sec-WebSocket-Version", version, sizeof(version)) < 0 ||
	    http_header_value(headers, "Sec-WebSocket-Key", key, sizeof(key)) < 0 ||
	    !ws_header_has_token(upgrade, "websocket") || !ws_header_has_token(connection, "Upgrade") ||
	    strcmp(version, "13") != 0 || !ws_key_valid(key))
		return -1;
	length = snprintf(combined, sizeof(combined), "%s%s", key, guid);
	if (length < 0 || (size_t)length >= sizeof(combined))
		return -1;
	sha1_digest(combined, (size_t)length, digest);
	base64_encode(digest, sizeof(digest), accept);
	length = snprintf(response, sizeof(response),
		"HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
		"Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", accept);
	return length > 0 && (size_t)length < sizeof(response) ? kvm_send_all(fd, response, (size_t)length) : -1;
}

int ws_send(struct websocket *ws, uint8_t opcode, const void *data, size_t length)
{
	uint8_t header[10];
	size_t header_length;
	header[0] = (uint8_t)(0x80U | opcode);
	if (length < 126) {
		header[1] = (uint8_t)length;
		header_length = 2;
	} else if (length <= UINT16_MAX) {
		header[1] = 126;
		header[2] = (uint8_t)(length >> 8);
		header[3] = (uint8_t)length;
		header_length = 4;
	} else {
		uint64_t value = length;
		unsigned i;
		header[1] = 127;
		for (i = 0; i < 8; ++i)
			header[9 - i] = (uint8_t)(value >> (i * 8));
		header_length = 10;
	}
	if (kvm_send_all(ws->fd, header, header_length) < 0)
		return -1;
	return length == 0 ? 0 : kvm_send_all(ws->fd, data, length);
}

int ws_send_close(struct websocket *ws, uint16_t code, const char *reason)
{
	uint8_t payload[125];
	size_t reason_len = reason != NULL ? strlen(reason) : 0;
	if (reason_len > sizeof(payload) - 2U)
		reason_len = sizeof(payload) - 2U;
	kvm_put_be16(payload, code);
	if (reason_len > 0)
		memcpy(payload + 2, reason, reason_len);
	return ws_send(ws, 8, payload, 2U + reason_len);
}

static int ws_recv_raw(struct websocket *ws, void *buffer, size_t length)
{
	uint8_t *bytes = buffer;
	while (length != 0) {
		ssize_t count = recv(ws->fd, bytes, length, 0);
		if (count == 0)
			return -1;
		if (count < 0) {
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				if (ws->fail_on_timeout || kvm_stopping)
					return -1;
				continue;
			}
			return -1;
		}
		bytes += count;
		length -= (size_t)count;
	}
	return 0;
}

static int ws_next_data(struct websocket *ws)
{
	for (;;) {
		uint8_t header[2], extended[8], control[125];
		uint64_t length;
		uint8_t opcode;
		bool final;
		unsigned i;
		if (ws_recv_raw(ws, header, sizeof(header)) < 0 || (header[0] & 0x70U) != 0 ||
		    (header[1] & 0x80U) == 0)
			return -1;
		final = (header[0] & 0x80U) != 0;
		opcode = header[0] & 0x0fU;
		length = header[1] & 0x7fU;
		if (length == 126) {
			if (ws_recv_raw(ws, extended, 2) < 0)
				return -1;
			length = ((uint64_t)extended[0] << 8) | extended[1];
		} else if (length == 127) {
			if (ws_recv_raw(ws, extended, 8) < 0 || (extended[0] & 0x80U) != 0)
				return -1;
			length = 0;
			for (i = 0; i < 8; ++i)
				length = (length << 8) | extended[i];
		}
		if (length > WS_MAX_FRAME || ws_recv_raw(ws, ws->mask, sizeof(ws->mask)) < 0)
			return -1;
		ws->mask_offset = 0;
		if ((opcode & 8U) != 0) {
			if (!final || length > sizeof(control))
				return -1;
			if (ws_recv_raw(ws, control, (size_t)length) < 0)
				return -1;
			for (i = 0; i < length; ++i)
				control[i] ^= ws->mask[i & 3U];
			if (opcode == 8) {
				ws_send(ws, 8, control, (size_t)length);
				return -1;
			}
			if (opcode == 9 && ws_send(ws, 10, control, (size_t)length) < 0)
				return -1;
			if (opcode != 9 && opcode != 10)
				return -1;
			continue;
		}
		if (opcode == 2) {
			if (ws->fragmented)
				return -1;
			ws->fragmented = !final;
		} else if (opcode == 0) {
			if (!ws->fragmented)
				return -1;
			if (final)
				ws->fragmented = false;
		} else {
			return -1;
		}
		ws->remaining = length;
		if (length != 0)
			return 0;
	}
}

int ws_handle_idle(struct websocket *ws)
{
	for (;;) {
		struct pollfd pfd = {.fd = ws->fd, .events = POLLIN};
		int rc = poll(&pfd, 1, 0);
		uint8_t header[2], mask[4], control[125];
		uint8_t opcode;
		uint8_t length;
		unsigned i;

		if (rc < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (rc == 0)
			return 0;
		if ((pfd.revents & (POLLERR | POLLNVAL)) != 0)
			return -1;
		if ((pfd.revents & POLLIN) == 0)
			return (pfd.revents & POLLHUP) != 0 ? -1 : 0;

		if (ws_recv_raw(ws, header, sizeof(header)) < 0 || (header[0] & 0x70U) != 0 ||
		    (header[1] & 0x80U) == 0)
			return -1;
		opcode = header[0] & 0x0fU;
		length = header[1] & 0x7fU;
		if ((header[0] & 0x80U) == 0 || (opcode & 8U) == 0 || length > sizeof(control))
			return -1;
		if (ws_recv_raw(ws, mask, sizeof(mask)) < 0 ||
		    (length != 0 && ws_recv_raw(ws, control, length) < 0))
			return -1;
		for (i = 0; i < length; ++i)
			control[i] ^= mask[i & 3U];
		if (opcode == 8) {
			ws_send(ws, 8, control, length);
			return -1;
		}
		if (opcode == 9) {
			if (ws_send(ws, 10, control, length) < 0)
				return -1;
		} else if (opcode != 10) {
			return -1;
		}
	}
}

static void ws_unmask(uint8_t *bytes, size_t count, const uint8_t mask[4], unsigned *offset)
{
	unsigned off = *offset & 3U;

	while (count != 0 && (((uintptr_t)bytes) & 3U) != 0) {
		*bytes++ ^= mask[off];
		off = (off + 1U) & 3U;
		count--;
	}
	if (count >= 4U) {
		uint8_t rot[4] = {
			mask[off],
			mask[(off + 1U) & 3U],
			mask[(off + 2U) & 3U],
			mask[(off + 3U) & 3U],
		};
		uint32_t mask32;
		memcpy(&mask32, rot, sizeof(mask32));
		while (count >= 4U) {
			uint32_t word;
			memcpy(&word, bytes, sizeof(word));
			word ^= mask32;
			memcpy(bytes, &word, sizeof(word));
			bytes += 4;
			count -= 4U;
		}
	}
	while (count != 0) {
		*bytes++ ^= mask[off];
		off = (off + 1U) & 3U;
		count--;
	}
	*offset = off;
}

int ws_read(struct websocket *ws, void *buffer, size_t length)
{
	uint8_t *bytes = buffer;
	while (length != 0) {
		size_t count;
		if (ws->remaining == 0 && ws_next_data(ws) < 0)
			return -1;
		count = ws->remaining < length ? (size_t)ws->remaining : length;
		if (ws_recv_raw(ws, bytes, count) < 0)
			return -1;
		ws_unmask(bytes, count, ws->mask, &ws->mask_offset);
		ws->remaining -= count;
		bytes += count;
		length -= count;
	}
	return 0;
}
