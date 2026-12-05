#define _GNU_SOURCE
#include "rfb.h"
#include "hid_keymap.h"
#include "host_ctl.h"
#include "input_iusb.h"
#include "util.h"
#include "video.h"
#include "ws.h"

#include <errno.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RFB_MAX_CUT_TEXT (1024U * 1024U)
#define RFB_MAX_PASTE (16U * 1024U)

struct rfb_client {
	struct websocket ws;
	uint16_t width;
	uint16_t height;
	uint64_t frame_sequence;
	bool tight;
	bool desktop_size;
	bool xvp;
	uint8_t keyboard[8];
	uint8_t buttons;
};

static int rfb_send(struct rfb_client *client, const void *data, size_t length)
{
	return ws_send(&client->ws, 2, data, length);
}

static int rfb_send_xvp(struct rfb_client *client, uint8_t operation)
{
	uint8_t message[4] = {250, 0, 1, operation};
	return rfb_send(client, message, sizeof(message));
}

static int rfb_xvp_operation(struct rfb_client *client, uint8_t operation)
{
	const char *action;
	if (!client->xvp)
		return -1;
	switch (operation) {
	case 2: action = "soft"; break;
	case 3: action = "cycle"; break;
	case 4: return rfb_send_xvp(client, 0);
	default: return -1;
	}
	if (host_ctl_run_power(action, NULL, 0) < 0)
		return rfb_send_xvp(client, 0);
	return 0;
}

static void rfb_key_event(struct rfb_client *client, bool down, uint32_t keysym)
{
	uint8_t modifier;
	uint8_t usage = hid_keysym_to_usage(keysym, &modifier);
	unsigned i;
	bool changed = false;
	if (!input_is_enabled() || (usage == 0 && modifier == 0))
		return;
	if (modifier != 0) {
		uint8_t previous = client->keyboard[0];
		if (down) client->keyboard[0] |= modifier;
		else client->keyboard[0] &= (uint8_t)~modifier;
		changed = previous != client->keyboard[0];
	} else if (down) {
		for (i = 2; i < 8; ++i) {
			if (client->keyboard[i] == usage)
				break;
			if (client->keyboard[i] == 0) {
				client->keyboard[i] = usage;
				changed = true;
				break;
			}
		}
	} else {
		for (i = 2; i < 8; ++i)
			if (client->keyboard[i] == usage) {
				client->keyboard[i] = 0;
				changed = true;
			}
	}
	if (!changed)
		return;
	input_send_keyboard_retry(client->keyboard);
}

static void rfb_pointer_event(struct rfb_client *client, uint8_t mask, uint16_t x, uint16_t y)
{
	uint8_t buttons = (mask & 1U) | ((mask & 4U) >> 1) | ((mask & 2U) << 1);
	int wheel = 0;
	uint16_t scaled_x, scaled_y;
	if (!input_is_enabled())
		return;
	if ((mask & 8U) != 0) wheel++;
	if ((mask & 16U) != 0) wheel--;
	if (x >= client->width) x = client->width - 1;
	if (y >= client->height) y = client->height - 1;
	scaled_x = client->width <= 1 ? 0 : (uint16_t)(((uint32_t)x * 32767U) / (client->width - 1));
	scaled_y = client->height <= 1 ? 0 : (uint16_t)(((uint32_t)y * 32767U) / (client->height - 1));
	client->buttons = buttons;
	input_send_mouse(buttons, scaled_x, scaled_y, (int8_t)wheel);
}

static size_t tight_length(uint8_t output[3], size_t length)
{
	output[0] = (uint8_t)(length & 0x7fU);
	if (length < 128)
		return 1;
	output[0] |= 0x80;
	output[1] = (uint8_t)((length >> 7) & 0x7fU);
	if (length < 16384)
		return 2;
	output[1] |= 0x80;
	output[2] = (uint8_t)(length >> 14);
	return 3;
}

static int rfb_framebuffer_update(struct rfb_client *client, bool force_full)
{
	struct capture_frame frame;
	uint8_t header[4 + 12 * 2 + 4];
	uint8_t compact[3];
	size_t offset = 4;
	size_t compact_size;
	bool resized;
	if (!client->tight)
		return 0;
	if (video_capture_for_client(&frame, client->frame_sequence, force_full) < 0) {
		static const uint8_t empty_update[4] = {0, 0, 0, 0};
		struct timespec pause = {
			.tv_sec = 0,
			.tv_nsec = errno == ENODATA ? 250000000L : 50000000L,
		};
		nanosleep(&pause, NULL);
		return rfb_send(client, empty_update, sizeof(empty_update));
	}
	if (frame.jpeg_size > 0x3fffffU) {
		video_free_frame(&frame);
		return 0;
	}
	resized = frame.framebuffer_width != client->width || frame.framebuffer_height != client->height;
	if (resized && !client->desktop_size) {
		video_free_frame(&frame);
		return -1;
	}
	memset(header, 0, sizeof(header));
	kvm_put_be16(header + 2, resized ? 2 : 1);
	if (resized) {
		kvm_put_be16(header + offset + 4, frame.framebuffer_width);
		kvm_put_be16(header + offset + 6, frame.framebuffer_height);
		kvm_put_be32(header + offset + 8, (uint32_t)-223);
		offset += 12;
		client->width = frame.framebuffer_width;
		client->height = frame.framebuffer_height;
	}
	kvm_put_be16(header + offset, frame.x);
	kvm_put_be16(header + offset + 2, frame.y);
	kvm_put_be16(header + offset + 4, frame.width);
	kvm_put_be16(header + offset + 6, frame.height);
	kvm_put_be32(header + offset + 8, 7);
	offset += 12;
	header[offset++] = 0x90;
	compact_size = tight_length(compact, frame.jpeg_size);
	memcpy(header + offset, compact, compact_size);
	offset += compact_size;
	if (rfb_send(client, header, offset) < 0 || rfb_send(client, frame.jpeg, frame.jpeg_size) < 0) {
		video_free_frame(&frame);
		return -1;
	}
	client->frame_sequence = frame.sequence;
	video_free_frame(&frame);
	return 0;
}

static int rfb_server_init(struct rfb_client *client)
{
	static const char name[] = "AMI native KVM";
	uint8_t message[24 + sizeof(name) - 1];
	uint16_t width;
	uint16_t height;
	video_get_dimensions(&width, &height);
	client->width = width;
	client->height = height;
	memset(message, 0, sizeof(message));
	kvm_put_be16(message, width);
	kvm_put_be16(message + 2, height);
	message[4] = 32; message[5] = 24; message[6] = 0; message[7] = 1;
	kvm_put_be16(message + 8, 255); kvm_put_be16(message + 10, 255); kvm_put_be16(message + 12, 255);
	message[14] = 16; message[15] = 8; message[16] = 0;
	kvm_put_be32(message + 20, sizeof(name) - 1);
	memcpy(message + 24, name, sizeof(name) - 1);
	return rfb_send(client, message, sizeof(message));
}

static void rfb_release_input(struct rfb_client *client)
{
	input_release_all();
	memset(client->keyboard, 0, sizeof(client->keyboard));
	client->buttons = 0;
}

int rfb_session(int fd)
{
	struct rfb_client client = {.ws = {.fd = fd}};
	uint8_t buffer[20];
	static const char version[] = "RFB 003.008\n";
	static const uint8_t security[] = {1, 1};
	static const uint8_t security_result[] = {0, 0, 0, 0};

	if (rfb_send(&client, version, sizeof(version) - 1) < 0 ||
	    ws_read(&client.ws, buffer, 12) < 0 || memcmp(buffer, version, 12) != 0 ||
	    rfb_send(&client, security, sizeof(security)) < 0 ||
	    ws_read(&client.ws, buffer, 1) < 0 || buffer[0] != 1 ||
	    rfb_send(&client, security_result, sizeof(security_result)) < 0 ||
	    ws_read(&client.ws, buffer, 1) < 0 || rfb_server_init(&client) < 0)
		goto fail;

	while (!kvm_stopping && ws_read(&client.ws, buffer, 1) == 0) {
		switch (buffer[0]) {
		case 0:
			if (ws_read(&client.ws, buffer, 19) < 0) goto fail;
			break;
		case 2: {
			uint16_t count;
			unsigned i;
			bool supports_xvp = false;
			if (ws_read(&client.ws, buffer, 3) < 0) goto fail;
			count = kvm_read_be16(buffer + 1);
			if (count > 4096) goto fail;
			client.tight = false;
			client.desktop_size = false;
			for (i = 0; i < count; ++i) {
				uint32_t encoding;
				if (ws_read(&client.ws, buffer, 4) < 0) goto fail;
				encoding = kvm_read_be32(buffer);
				if (encoding == 7) client.tight = true;
				if (encoding == (uint32_t)-223) client.desktop_size = true;
				if (encoding == (uint32_t)-309) supports_xvp = true;
			}
			if (supports_xvp && host_ctl_has_power_helper() && !client.xvp) {
				client.xvp = true;
				if (rfb_send_xvp(&client, 1) < 0) goto fail;
			}
			break;
		}
		case 3:
			if (ws_read(&client.ws, buffer, 9) < 0 ||
			    rfb_framebuffer_update(&client, buffer[0] == 0) < 0)
				goto fail;
			break;
		case 4:
			if (ws_read(&client.ws, buffer, 7) < 0) goto fail;
			rfb_key_event(&client, buffer[0] != 0, kvm_read_be32(buffer + 3));
			break;
		case 5:
			if (ws_read(&client.ws, buffer, 5) < 0) goto fail;
			rfb_pointer_event(&client, buffer[0], kvm_read_be16(buffer + 1), kvm_read_be16(buffer + 3));
			break;
		case 6: {
			uint32_t length;
			uint8_t *text = NULL;
			if (ws_read(&client.ws, buffer, 7) < 0) goto fail;
			length = kvm_read_be32(buffer + 3);
			if (length > RFB_MAX_CUT_TEXT) goto fail;
			if (length <= RFB_MAX_PASTE && length != 0) {
				text = malloc(length);
				if (text == NULL || ws_read(&client.ws, text, length) < 0) {
					free(text);
					goto fail;
				}
				input_paste_text(text, length, client.keyboard);
				free(text);
			} else {
				while (length != 0) {
					size_t count = length < sizeof(buffer) ? length : sizeof(buffer);
					if (ws_read(&client.ws, buffer, count) < 0) goto fail;
					length -= (uint32_t)count;
				}
			}
			break;
		}
		case 250:
			if (ws_read(&client.ws, buffer, 3) < 0 || buffer[0] != 0 ||
			    buffer[1] != 1 || rfb_xvp_operation(&client, buffer[2]) < 0)
				goto fail;
			break;
		default:
			goto fail;
		}
	}
fail:
	rfb_release_input(&client);
	return -1;
}
