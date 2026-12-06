#ifndef KVM_VMEDIA_SOURCE_H
#define KVM_VMEDIA_SOURCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VMEDIA_HTTP_CACHE_SIZE (256U * 1024U)
#define VMEDIA_WS_OP_READ 1U
#define VMEDIA_WS_REQ_SIZE 17U
#define VMEDIA_WS_RESP_HDR_SIZE 9U

struct vmedia_http_url {
	char host[256];
	uint16_t port;
	char path[512];
};

struct vmedia_source;

int vmedia_parse_http_url(const char *url, struct vmedia_http_url *out);

struct vmedia_source *vmedia_source_open_http(const char *url, char *err, size_t err_size);
struct vmedia_source *vmedia_source_open_file(const char *path, bool readonly, bool unlink_on_close,
	char *err, size_t err_size);
struct vmedia_source *vmedia_source_open_ws(int ws_fd, uint64_t total_bytes, char *err, size_t err_size);
void vmedia_source_close_with_status(struct vmedia_source *src, uint16_t ws_code, const char *reason);
void vmedia_source_close(struct vmedia_source *src);

int vmedia_source_watch_fd(const struct vmedia_source *src);
int vmedia_source_handle_idle(struct vmedia_source *src);
void vmedia_source_abort(struct vmedia_source *src);
bool vmedia_source_is_disconnected(const struct vmedia_source *src);
int vmedia_source_send_ready(struct vmedia_source *src, int usb_slot);

uint64_t vmedia_source_size(const struct vmedia_source *src);
bool vmedia_source_is_readonly(const struct vmedia_source *src);
int vmedia_source_read(void *ctx, uint64_t offset, uint8_t *buf, size_t len);
int vmedia_source_write(void *ctx, uint64_t offset, const uint8_t *buf, size_t len);

#endif
