#ifndef KVM_WS_H
#define KVM_WS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define WS_MAX_FRAME (1024ULL * 1024ULL)

struct websocket {
	int fd;
	uint64_t remaining;
	uint8_t mask[4];
	unsigned mask_offset;
	bool fragmented;
	bool fail_on_timeout;
};

void sha1_digest(const void *input, size_t length, uint8_t digest[20]);
void base64_encode(const uint8_t *input, size_t length, char *output);
bool ws_header_has_token(const char *value, const char *wanted);
bool ws_key_valid(const char *key);
int ws_handshake(int fd, const char *headers);
int ws_send(struct websocket *ws, uint8_t opcode, const void *data, size_t length);
int ws_send_close(struct websocket *ws, uint16_t code, const char *reason);
int ws_handle_idle(struct websocket *ws);
int ws_read(struct websocket *ws, void *buffer, size_t length);

#endif
