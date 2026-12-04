#ifndef VMEDIA_HTTP_H
#define VMEDIA_HTTP_H

#include <stdbool.h>
#include <stddef.h>

/* Handles the authenticated Remote Media API namespace. */
bool vmedia_http_handle(int fd, const char *helper, const char *method,
	const char *path, const char *body, size_t body_length);

#endif
