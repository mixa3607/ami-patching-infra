#ifndef KVM_HTTP_H
#define KVM_HTTP_H

#include "http_parse.h"

int http_init(const char *web_root, const char *auth_file);
void http_shutdown(void);
void http_handle_client(int fd);

#endif
