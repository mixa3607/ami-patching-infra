#define _GNU_SOURCE
#include "http_parse.h"
#include "util.h"
#include "ws.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static char expected_authorization[256];

int http_load_auth_file(const char *path)
{
	char line[128];
	char encoded[192];
	char *separator;
	struct stat metadata;
	int fd;
	FILE *file;
	size_t raw_len;

	fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (fstat(fd, &metadata) < 0 || !S_ISREG(metadata.st_mode) ||
	    (metadata.st_mode & 0077) != 0) {
		close(fd);
		return -1;
	}
	file = fdopen(fd, "r");
	if (file == NULL) {
		close(fd);
		return -1;
	}
	if (fgets(line, sizeof(line), file) == NULL) {
		fclose(file);
		return -1;
	}
	raw_len = strlen(line);
	if (raw_len == sizeof(line) - 1 && line[raw_len - 1] != '\n' && fgetc(file) != EOF) {
		fclose(file);
		return -1;
	}
	fclose(file);
	line[strcspn(line, "\r\n")] = '\0';
	separator = strchr(line, ':');
	if (separator == NULL || separator == line || separator[1] == '\0' ||
	    strchr(separator + 1, ':') != NULL)
		return -1;
	base64_encode((const uint8_t *)line, strlen(line), encoded);
	return snprintf(expected_authorization, sizeof(expected_authorization), "Basic %s", encoded) <
		(int)sizeof(expected_authorization) ? 0 : -1;
}

void http_clear_auth(void)
{
	expected_authorization[0] = '\0';
}

bool http_has_auth(void)
{
	return expected_authorization[0] != '\0';
}

int http_header_value(const char *headers, const char *name, char *value, size_t value_size)
{
	const char *line = strstr(headers, "\r\n");
	size_t name_length = strlen(name);
	if (line == NULL)
		return -1;
	line += 2;
	while (line[0] != '\r' || line[1] != '\n') {
		const char *end = strstr(line, "\r\n");
		const char *start;
		size_t length;
		if (end == NULL)
			return -1;
		if ((size_t)(end - line) > name_length && line[name_length] == ':' &&
		    strncasecmp(line, name, name_length) == 0) {
			start = line + name_length + 1;
			while (start < end && (*start == ' ' || *start == '\t'))
				start++;
			while (end > start && (end[-1] == ' ' || end[-1] == '\t'))
				end--;
			length = (size_t)(end - start);
			if (length + 1 > value_size)
				return -1;
			memcpy(value, start, length);
			value[length] = '\0';
			return 0;
		}
		line = end + 2;
	}
	return -1;
}

int http_parse_content_length_limit(const char *headers, const char *header_end,
	size_t max_length, size_t *out_length)
{
	const char *line = headers;
	*out_length = 0;
	while ((line = strchr(line, '\n')) != NULL && line < header_end) {
		line++;
		if (line >= header_end)
			break;
		if ((size_t)(header_end - line) >= 15 && strncasecmp(line, "Content-Length:", 15) == 0) {
			const char *p = line + 15;
			char *end;
			unsigned long value;
			while (p < header_end && (*p == ' ' || *p == '\t'))
				p++;
			if (p >= header_end || *p < '0' || *p > '9')
				return -1;
			errno = 0;
			value = strtoul(p, &end, 10);
			while (end < header_end && (*end == ' ' || *end == '\t'))
				end++;
			if (errno != 0 || (*end != '\r' && *end != '\n') || value > max_length)
				return -1;
			*out_length = (size_t)value;
			return 0;
		}
	}
	return 0;
}

int http_parse_content_length(const char *headers, const char *header_end, size_t *out_length)
{
	return http_parse_content_length_limit(headers, header_end, HTTP_BUFFER_SIZE, out_length);
}

static int hex_digit(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

int http_parse_form_value(const char *query, const char *name, char *out, size_t out_size)
{
	const char *p = query;
	size_t name_len = strlen(name);
	if (query == NULL || out == NULL || out_size == 0)
		return -1;
	while (*p != '\0') {
		const char *amp = strchr(p, '&');
		const char *end = amp != NULL ? amp : p + strlen(p);
		if ((size_t)(end - p) > name_len && strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
			const char *v = p + name_len + 1;
			size_t w = 0;
			while (v < end) {
				char ch = *v++;
				if (ch == '+') {
					ch = ' ';
				} else if (ch == '%' && v + 1 < end) {
					int hi = hex_digit(v[0]);
					int lo = hex_digit(v[1]);
					if (hi < 0 || lo < 0)
						return -1;
					ch = (char)((hi << 4) | lo);
					v += 2;
				}
				if (ch == '\0' || w + 1U >= out_size)
					return -1;
				out[w++] = ch;
			}
			out[w] = '\0';
			return 0;
		}
		if (amp == NULL)
			break;
		p = amp + 1;
	}
	return -1;
}

int http_parse_number(const char *body, const char *name, long *value)
{
	const char *position = body;
	size_t name_length = strlen(name);
	while ((position = strstr(position, name)) != NULL) {
		char *end;
		if ((position == body || position[-1] == '&') && position[name_length] == '=') {
			errno = 0;
			*value = strtol(position + name_length + 1, &end, 10);
			return errno == 0 && (end[0] == '&' || end[0] == '\0') ? 0 : -1;
		}
		position += name_length;
	}
	return -1;
}

bool http_request_authorized(const char *headers)
{
	char authorization[256];
	size_t expected_length;
	size_t actual_length;
	unsigned difference = 0;
	size_t i;
	if (expected_authorization[0] == '\0')
		return true;
	if (http_header_value(headers, "Authorization", authorization, sizeof(authorization)) < 0)
		return false;
	expected_length = strlen(expected_authorization);
	actual_length = strlen(authorization);
	if (actual_length != expected_length)
		return false;
	for (i = 0; i < expected_length; ++i)
		difference |= (unsigned)(authorization[i] ^ expected_authorization[i]);
	return difference == 0;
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
	if (size > 0 && (size_t)size < sizeof(header) && kvm_send_all(fd, header, (size_t)size) == 0 && length != 0)
		kvm_send_all(fd, body, length);
}

void http_send_unauthorized(int fd)
{
	static const char response[] =
		"HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"Native KVM\"\r\n"
		"Content-Length: 0\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
	kvm_send_all(fd, response, sizeof(response) - 1);
}
