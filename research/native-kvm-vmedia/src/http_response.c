#include "http_response.h"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/socket.h>

int http_send_all(int fd, const void *buffer, size_t length)
{
	const uint8_t *data = buffer;
	while (length != 0) {
		ssize_t done = send(fd, data, length, MSG_NOSIGNAL);
		if (done < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		data += done;
		length -= (size_t)done;
	}
	return 0;
}

void http_send_response(int fd, int status, const char *reason, const char *type,
	const void *body, size_t length)
{
	char header[512];
	int size = snprintf(header, sizeof(header),
		"HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\n"
		"Cache-Control: no-store, no-cache, must-revalidate\r\nConnection: close\r\n"
		"X-Content-Type-Options: nosniff\r\n\r\n",
		status, reason, type, (unsigned long)length);
	if (size > 0 && (size_t)size < sizeof(header) &&
	    http_send_all(fd, header, (size_t)size) == 0 && length != 0)
		http_send_all(fd, body, length);
}
