#define _GNU_SOURCE
#include "hid_keymap.h"
#include "http_parse.h"
#include "util.h"
#include "vmedia_scsi.h"
#include "vmedia_source.h"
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

static void test_http_form_values_and_url_parse(void)
{
	char out[128];
	struct vmedia_http_url u;

	assert(http_parse_form_value("drive=cd&source=http%3A%2F%2F10.0.0.1%3A8000%2Fa+b.iso&readonly=1",
		"source", out, sizeof(out)) == 0);
	assert(strcmp(out, "http://10.0.0.1:8000/a b.iso") == 0);
	assert(http_parse_form_value("drive=hd", "drive", out, sizeof(out)) == 0 && strcmp(out, "hd") == 0);
	assert(http_parse_form_value("drive=hd", "missing", out, sizeof(out)) < 0);

	assert(vmedia_parse_http_url("http://192.0.2.10:8080/images/boot.iso", &u) == 0);
	assert(strcmp(u.host, "192.0.2.10") == 0 && u.port == 8080 && strcmp(u.path, "/images/boot.iso") == 0);
	assert(vmedia_parse_http_url("http://example.local", &u) == 0);
	assert(strcmp(u.host, "example.local") == 0 && u.port == 80 && strcmp(u.path, "/") == 0);
	assert(vmedia_parse_http_url("https://example.local/a.iso", &u) < 0);
	assert(vmedia_parse_http_url("http://bad\r\nhost/a.iso", &u) < 0);
}

struct mem_disk {
	uint8_t data[4096];
};

static int mem_read(void *ctx, uint64_t offset, uint8_t *buf, size_t len)
{
	struct mem_disk *d = ctx;
	if (offset + len > sizeof(d->data))
		return -1;
	memcpy(buf, d->data + offset, len);
	return 0;
}

static int mem_write(void *ctx, uint64_t offset, const uint8_t *buf, size_t len)
{
	struct mem_disk *d = ctx;
	if (offset + len > sizeof(d->data))
		return -1;
	memcpy(d->data + offset, buf, len);
	return 0;
}

static void test_vmedia_iusb_and_scsi(void)
{
	uint8_t auth[IUSB_AUTH_PACKET_SIZE];
	uint8_t sum = 0;
	uint8_t ack[102];
	uint8_t status = 0;
	uint8_t instance = 0;
	struct mem_disk disk;
	struct vmedia_block_device dev;
	uint8_t req[IUSB_SCSI_HDR_SIZE + 512];
	uint8_t *resp = malloc(IUSB_MAX_PACKET_SIZE);
	size_t resp_len = 0;

	assert(resp != NULL);
	iusb_build_local_auth(auth);
	assert(memcmp(auth, IUSB_SIGNATURE, 8) == 0);
	assert(auth[41] == IUSB_CMD_LOCAL_AUTH);
	for (size_t i = 0; i < IUSB_HEADER_SIZE; ++i)
		sum = (uint8_t)(sum + auth[i]);
	assert(sum == 0);

	memset(ack, 0, sizeof(ack));
	memcpy(ack, IUSB_SIGNATURE, 8);
	ack[12] = 70;
	ack[23] = 2;
	ack[41] = IUSB_CMD_AUTH_ACK;
	ack[62] = IUSB_AUTH_ACCEPTED;
	assert(iusb_parse_auth_ack(ack, sizeof(ack), &status, &instance) == 0);
	assert(status == IUSB_AUTH_ACCEPTED && instance == 2);

	memset(&disk, 0, sizeof(disk));
	for (size_t i = 0; i < sizeof(disk.data); ++i)
		disk.data[i] = (uint8_t)(i & 0xFFU);

	memset(&dev, 0, sizeof(dev));
	dev.ctx = &disk;
	dev.total_bytes = sizeof(disk.data);
	dev.block_size = 512;
	dev.is_cdrom = false;
	dev.readonly = false;
	dev.media_changed = true;
	dev.read_at = mem_read;
	dev.write_at = mem_write;

	/* First TUR returns UNIT ATTENTION (06/28/00) */
	memset(req, 0, sizeof(req));
	memcpy(req, IUSB_SIGNATURE, 8);
	req[41] = 0x00;
	assert(vmedia_handle_scsi_packet(&dev, 2, req, IUSB_SCSI_HDR_SIZE, resp, IUSB_MAX_PACKET_SIZE, &resp_len) == VMEDIA_SCSI_RESPOND);
	assert(resp_len == IUSB_SCSI_HDR_SIZE && resp[53] == 1 && resp[54] == 0x06 && resp[55] == 0x28);

	/* READ CAPACITY(10) -> last_lba=7, block_size=512 */
	req[41] = 0x25;
	assert(vmedia_handle_scsi_packet(&dev, 2, req, IUSB_SCSI_HDR_SIZE, resp, IUSB_MAX_PACKET_SIZE, &resp_len) == VMEDIA_SCSI_RESPOND);
	assert(resp_len == IUSB_SCSI_HDR_SIZE + 8 && resp[53] == 0);
	assert(kvm_read_be32(resp + 61) == 7U && kvm_read_be32(resp + 65) == 512U);

	/* READ(10) LBA 1, 1 block */
	req[41] = 0x28;
	kvm_put_be32(req + 43, 1U);
	kvm_put_be16(req + 48, 1U);
	assert(vmedia_handle_scsi_packet(&dev, 2, req, IUSB_SCSI_HDR_SIZE, resp, IUSB_MAX_PACKET_SIZE, &resp_len) == VMEDIA_SCSI_RESPOND);
	assert(resp_len == IUSB_SCSI_HDR_SIZE + 512U && resp[53] == 0);
	assert(memcmp(resp + 61, disk.data + 512, 512) == 0);

	/* WRITE(10) LBA 2, 1 block */
	req[41] = 0x2A;
	kvm_put_be32(req + 43, 2U);
	kvm_put_be16(req + 48, 1U);
	memset(req + 61, 0xAB, 512);
	assert(vmedia_handle_scsi_packet(&dev, 2, req, IUSB_SCSI_HDR_SIZE + 512U, resp, IUSB_MAX_PACKET_SIZE, &resp_len) == VMEDIA_SCSI_RESPOND);
	assert(resp_len == IUSB_SCSI_HDR_SIZE && resp[53] == 0);
	assert(disk.data[1024] == 0xAB && disk.data[1535] == 0xAB);

	/* Heartbeat echo */
	memset(req, 0, sizeof(req));
	memcpy(req, IUSB_SIGNATURE, 8);
	req[12] = 30;
	req[41] = IUSB_CMD_HEARTBEAT;
	assert(vmedia_handle_scsi_packet(&dev, 2, req, IUSB_HB_PACKET_SIZE, resp, IUSB_MAX_PACKET_SIZE, &resp_len) == VMEDIA_SCSI_RESPOND);
	assert(resp_len == IUSB_HB_PACKET_SIZE && resp[41] == IUSB_CMD_HEARTBEAT && resp[23] == 2);

	/* CD READ TOC */
	dev.is_cdrom = true;
	dev.block_size = 2048;
	memset(req, 0, sizeof(req));
	memcpy(req, IUSB_SIGNATURE, 8);
	req[41] = 0x43;
	req[47] = 0;
	kvm_put_be16(req + 48, 20);
	assert(vmedia_handle_scsi_packet(&dev, 0, req, IUSB_SCSI_HDR_SIZE, resp, IUSB_MAX_PACKET_SIZE, &resp_len) == VMEDIA_SCSI_RESPOND);
	assert(resp_len == IUSB_SCSI_HDR_SIZE + 20U && resp[53] == 0);

	/* Host eject via START STOP UNIT (LoEj=1, Start=0) */
	memset(req, 0, sizeof(req));
	memcpy(req, IUSB_SIGNATURE, 8);
	req[41] = 0x1B;
	req[45] = 0x02;
	assert(vmedia_handle_scsi_packet(&dev, 0, req, IUSB_SCSI_HDR_SIZE, resp, IUSB_MAX_PACKET_SIZE, &resp_len) == VMEDIA_SCSI_EJECTED);

	free(resp);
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
	test_http_form_values_and_url_parse();
	test_vmedia_iusb_and_scsi();
	puts("native-kvm protocol tests passed");
	return 0;
}
