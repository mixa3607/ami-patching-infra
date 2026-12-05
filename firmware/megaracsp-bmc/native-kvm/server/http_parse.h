#ifndef KVM_HTTP_PARSE_H
#define KVM_HTTP_PARSE_H

#include <stdbool.h>
#include <stddef.h>

#define HTTP_BUFFER_SIZE 8192

int http_load_auth_file(const char *path);
void http_clear_auth(void);
bool http_has_auth(void);

int http_header_value(const char *headers, const char *name, char *value, size_t value_size);
int http_parse_content_length(const char *headers, const char *header_end, size_t *out_length);
int http_parse_content_length_limit(const char *headers, const char *header_end,
	size_t max_length, size_t *out_length);
int http_parse_number(const char *body, const char *name, long *value);
int http_parse_form_value(const char *query, const char *name, char *out, size_t out_size);
bool http_request_authorized(const char *headers);

void http_send_response(int fd, int status, const char *reason, const char *type,
	const void *body, size_t length);
void http_send_unauthorized(int fd);

#endif
