#define _GNU_SOURCE
#include "hid_keymap.h"
#include "http_parse.h"
#include "util.h"
#include "ws.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static void test_sha1_and_base64_rfc6455(void)
{
	const char *input = "dGhlIHNhbXBsZSBub25jZQ==258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
	uint8_t digest[20];
	char encoded[32];

	sha1_digest(input, strlen(input), digest);
	base64_encode(digest, sizeof(digest), encoded);
	assert(strcmp(encoded, "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=") == 0);
}

static void test_ws_key_and_tokens(void)
{
	assert(ws_key_valid("dGhlIHNhbXBsZSBub25jZQ=="));
	assert(!ws_key_valid("short=="));
	assert(!ws_key_valid("dGhlIHNhbXBsZSBub25jZR==")); /* non-zero trailing bits */
	assert(!ws_key_valid("dGhlIHNhbXBsZSBub25jZQ!="));

	assert(ws_header_has_token("keep-alive, Upgrade", "upgrade"));
	assert(ws_header_has_token("websocket", "WebSocket"));
	assert(!ws_header_has_token("keep-alive, upgraded", "upgrade"));
}

static void test_http_headers_and_content_length(void)
{
	const char *req =
		"POST /input/mouse HTTP/1.1\r\n"
		"Host: bmc\r\n"
		"Content-Length:   42 \r\n"
		"X-Custom:  hello world \t\r\n"
		"\r\n";
	const char *end = strstr(req, "\r\n\r\n");
	char val[64];
	size_t len = 999;

	assert(end != NULL);
	assert(http_header_value(req, "x-custom", val, sizeof(val)) == 0);
	assert(strcmp(val, "hello world") == 0);
	assert(http_header_value(req, "Missing", val, sizeof(val)) < 0);

	assert(http_parse_content_length(req, end, &len) == 0);
	assert(len == 42);

	/* Malformed and oversized Content-Length must fail cleanly. */
	const char *bad1 = "POST / HTTP/1.1\r\nContent-Length: 12abc\r\n\r\n";
	assert(http_parse_content_length(bad1, strstr(bad1, "\r\n\r\n"), &len) < 0);

	const char *bad2 = "POST / HTTP/1.1\r\nContent-Length: 999999\r\n\r\n";
	assert(http_parse_content_length(bad2, strstr(bad2, "\r\n\r\n"), &len) < 0);

	const char *bad3 = "POST / HTTP/1.1\r\nContent-Length: -5\r\n\r\n";
	assert(http_parse_content_length(bad3, strstr(bad3, "\r\n\r\n"), &len) < 0);

	/* Body containing a fake Content-Length header must not be parsed. */
	const char *no_cl = "GET / HTTP/1.1\r\nHost: bmc\r\n\r\nContent-Length: 99999\r\n";
	assert(http_parse_content_length(no_cl, strstr(no_cl, "\r\n\r\n"), &len) == 0);
	assert(len == 0);
}

static void test_http_form_numbers(void)
{
	const char *body = "x=120&y=45&width=1024&height=768&buttons=1&wheel=-3";
	long v = 0;

	assert(http_parse_number(body, "x", &v) == 0 && v == 120);
	assert(http_parse_number(body, "wheel", &v) == 0 && v == -3);
	assert(http_parse_number(body, "missing", &v) < 0);
	assert(http_parse_number("myx=10", "x", &v) < 0);
	assert(http_parse_number("x=10abc", "x", &v) < 0);
}

static void test_http_basic_auth(void)
{
	char path[] = "/tmp/kvm-auth-test-XXXXXX";
	int fd = mkstemp(path);
	assert(fd >= 0);
	assert(fchmod(fd, 0600) == 0);
	assert(kvm_write_all_fd(fd, "admin:secret\n", 13) == 0);
	close(fd);

	assert(http_load_auth_file(path) == 0);
	assert(http_has_auth());
	assert(http_request_authorized("GET / HTTP/1.1\r\nAuthorization: Basic YWRtaW46c2VjcmV0\r\n\r\n"));
	assert(!http_request_authorized("GET / HTTP/1.1\r\nAuthorization: Basic YWRtaW46d3Jvbmc=\r\n\r\n"));
	assert(!http_request_authorized("GET / HTTP/1.1\r\nHost: bmc\r\n\r\n"));

	/* World-readable auth file must be rejected. */
	assert(chmod(path, 0644) == 0);
	assert(http_load_auth_file(path) < 0);

	unlink(path);
	http_clear_auth();
	assert(!http_has_auth());
	assert(http_request_authorized("GET / HTTP/1.1\r\nHost: bmc\r\n\r\n"));
}

static void test_ws_frame_roundtrip(void)
{
	int fds[2];
	struct websocket ws = {0};
	uint8_t frame[2 + 4 + 5] = {
		0x82, 0x85, 0x11, 0x22, 0x33, 0x44,
		'h' ^ 0x11, 'e' ^ 0x22, 'l' ^ 0x33, 'l' ^ 0x44, 'o' ^ 0x11,
	};
	char out[6] = {0};

	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
	assert(kvm_send_all(fds[0], frame, sizeof(frame)) == 0);
	ws.fd = fds[1];
	assert(ws_read(&ws, out, 5) == 0);
	assert(strcmp(out, "hello") == 0);
	close(fds[0]);
	close(fds[1]);
}

static void test_hid_keymap(void)
{
	uint8_t mod = 0xff;
	assert(hid_keysym_to_usage('a', &mod) == 4 && mod == 0);
	assert(hid_keysym_to_usage(0xffe1, &mod) == 0 && mod == 0x02); /* Left Shift */
	assert(hid_keysym_to_usage(0xffbe, &mod) == 0x3a && mod == 0); /* F1 */
	assert(hid_ascii_to_usage('A', &mod) == 4 && mod == 0x02);
	assert(hid_ascii_to_usage('!', &mod) == 0x1e && mod == 0x02);
	assert(hid_ascii_to_usage('\n', &mod) == 0x28 && mod == 0);
}

int main(void)
{
	test_sha1_and_base64_rfc6455();
	test_ws_key_and_tokens();
	test_http_headers_and_content_length();
	test_http_form_numbers();
	test_http_basic_auth();
	test_ws_frame_roundtrip();
	test_hid_keymap();
	puts("native-kvm protocol tests passed");
	return 0;
}
