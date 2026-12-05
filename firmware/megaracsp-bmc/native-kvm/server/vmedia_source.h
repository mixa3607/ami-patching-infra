#ifndef KVM_VMEDIA_SOURCE_H
#define KVM_VMEDIA_SOURCE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VMEDIA_HTTP_CACHE_SIZE (256U * 1024U)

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
void vmedia_source_close(struct vmedia_source *src);

uint64_t vmedia_source_size(const struct vmedia_source *src);
bool vmedia_source_is_readonly(const struct vmedia_source *src);
int vmedia_source_read(void *ctx, uint64_t offset, uint8_t *buf, size_t len);
int vmedia_source_write(void *ctx, uint64_t offset, const uint8_t *buf, size_t len);

#endif
