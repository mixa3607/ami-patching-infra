#ifndef HTTP_RESPONSE_H
#define HTTP_RESPONSE_H

#include <stddef.h>

int http_send_all(int fd, const void *buffer, size_t length);
void http_send_response(int fd, int status, const char *reason, const char *type,
	const void *body, size_t length);

#endif
