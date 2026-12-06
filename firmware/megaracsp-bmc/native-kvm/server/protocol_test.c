#define _GNU_SOURCE
#include "hid_keymap.h"
#include "http_parse.h"
#include "util.h"
#include "vmedia_scsi.h"
#include "vmedia_source.h"
#include "ws.h"

#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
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

struct ws_test_peer_ctx {
	int fd;
	const uint8_t *image;
	size_t image_len;
	unsigned requests_seen;
};

static int recv_all_test(int fd, void *buf, size_t len)
{
	uint8_t *p = buf;
	while (len > 0) {
		ssize_t n = recv(fd, p, len, 0);
		if (n <= 0)
			return -1;
		p += n;
		len -= (size_t)n;
	}
	return 0;
}

static int send_masked_ws_frame(int fd, uint8_t opcode, const uint8_t *payload, size_t len)
{
	static const uint8_t mask[4] = {0x37, 0xFA, 0x21, 0x3D};
	uint8_t hdr[14];
	size_t hlen = 0;
	uint8_t *masked = len > 0 ? malloc(len) : NULL;

	if (len > 0 && masked == NULL)
		return -1;
	hdr[0] = (uint8_t)(0x80U | (opcode & 0x0FU));
	if (len < 126) {
		hdr[1] = (uint8_t)(0x80U | len);
		hlen = 2;
	} else if (len <= 65535U) {
		hdr[1] = 0x80U | 126U;
		kvm_put_be16(hdr + 2, (uint16_t)len);
		hlen = 4;
	} else {
		hdr[1] = 0x80U | 127U;
		memset(hdr + 2, 0, 8);
		kvm_put_be32(hdr + 6, (uint32_t)len);
		hlen = 10;
	}
	memcpy(hdr + hlen, mask, 4);
	hlen += 4;
	for (size_t i = 0; i < len; ++i)
		masked[i] = payload[i] ^ mask[i & 3U];
	int rc = kvm_send_all(fd, hdr, hlen);
	if (rc == 0 && len > 0)
		rc = kvm_send_all(fd, masked, len);
	free(masked);
	return rc;
}

static int recv_server_ws_frame(int fd, uint8_t *opcode_out, uint8_t *buf, size_t cap, size_t *len_out)
{
	uint8_t hdr[2];
	uint64_t len;
	if (recv_all_test(fd, hdr, 2) < 0)
		return -1;
	assert((hdr[1] & 0x80U) == 0); /* server frames are unmasked */
	*opcode_out = hdr[0] & 0x0FU;
	len = hdr[1] & 0x7FU;
	if (len == 126) {
		uint8_t ext[2];
		if (recv_all_test(fd, ext, 2) < 0)
			return -1;
		len = kvm_read_be16(ext);
	} else if (len == 127) {
		uint8_t ext[8];
		if (recv_all_test(fd, ext, 8) < 0)
			return -1;
		len = 0;
		for (unsigned i = 0; i < 8; ++i)
			len = (len << 8) | ext[i];
	}
	if (len > cap)
		return -1;
	if (len > 0 && recv_all_test(fd, buf, (size_t)len) < 0)
		return -1;
	*len_out = (size_t)len;
	return 0;
}

static void *ws_browser_peer_thread(void *arg)
{
	struct ws_test_peer_ctx *ctx = arg;
	uint8_t buf[256];
	uint8_t op = 0;
	size_t len = 0;

	/* Expect initial ready text frame */
	assert(recv_server_ws_frame(ctx->fd, &op, buf, sizeof(buf) - 1, &len) == 0);
	assert(op == 1);
	buf[len] = '\0';
	assert(strstr((char *)buf, "\"mounted\":true") != NULL);

	/* Serve binary READ requests until server closes */
	while (recv_server_ws_frame(ctx->fd, &op, buf, sizeof(buf), &len) == 0) {
		if (op == 8)
			break;
		if (op == 10)
			continue;
		assert(op == 2 && len == VMEDIA_WS_REQ_SIZE && buf[0] == VMEDIA_WS_OP_READ);
		uint32_t seq = kvm_read_be32(buf + 1);
		uint64_t offset = 0;
		for (unsigned i = 0; i < 8; ++i)
			offset = (offset << 8) | buf[5 + i];
		uint32_t req_len = kvm_read_be32(buf + 13);
		assert(offset + req_len <= ctx->image_len);

		uint8_t *resp = malloc(VMEDIA_WS_RESP_HDR_SIZE + req_len);
		assert(resp != NULL);
		resp[0] = 0;
		kvm_put_be32(resp + 1, seq);
		kvm_put_be32(resp + 5, req_len);
		memcpy(resp + VMEDIA_WS_RESP_HDR_SIZE, ctx->image + offset, req_len);
		assert(send_masked_ws_frame(ctx->fd, 2, resp, VMEDIA_WS_RESP_HDR_SIZE + req_len) == 0);
		free(resp);
		ctx->requests_seen++;
	}
	return NULL;
}

static void test_vmedia_ws_ro_source(void)
{
	int fds[2];
	uint8_t image[9000];
	uint8_t read_buf[2048];
	char err[128] = {0};
	struct ws_test_peer_ctx peer = {0};
	pthread_t tid;
	struct vmedia_source *src;
	uint8_t ping_payload[4] = {'p', 'i', 'n', 'g'};

	for (size_t i = 0; i < sizeof(image); ++i)
		image[i] = (uint8_t)((i * 31U + 7U) & 0xFFU);

	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
	peer.fd = fds[0];
	peer.image = image;
	peer.image_len = sizeof(image);
	assert(pthread_create(&tid, NULL, ws_browser_peer_thread, &peer) == 0);

	src = vmedia_source_open_ws(fds[1], sizeof(image), err, sizeof(err));
	assert(src != NULL);
	assert(vmedia_source_is_readonly(src));
	assert(vmedia_source_size(src) == sizeof(image));
	assert(vmedia_source_watch_fd(src) == fds[1]);
	assert(vmedia_source_send_ready(src, 1) == 0);

	/* Write must be rejected on RO WebSocket source */
	assert(vmedia_source_write(src, 0, read_buf, 512) < 0);

	/* First read fills 256 KiB read-ahead window (clamped to image size = 9000) */
	assert(vmedia_source_read(src, 0, read_buf, 512) == 0);
	assert(memcmp(read_buf, image, 512) == 0);

	/* Second read from different offset hits read-ahead cache (no extra WS round-trip) */
	assert(vmedia_source_read(src, 4096, read_buf, 1024) == 0);
	assert(memcmp(read_buf, image + 4096, 1024) == 0);

	/* Read crossing EOF zero-pads trailing bytes */
	memset(read_buf, 0xCC, sizeof(read_buf));
	assert(vmedia_source_read(src, 8500, read_buf, 1024) == 0);
	assert(memcmp(read_buf, image + 8500, 500) == 0);
	for (size_t i = 500; i < 1024; ++i)
		assert(read_buf[i] == 0);

	/* Idle ping is handled cleanly without disconnecting */
	assert(send_masked_ws_frame(fds[0], 9, ping_payload, sizeof(ping_payload)) == 0);
	assert(vmedia_source_handle_idle(src) == 0);
	assert(!vmedia_source_is_disconnected(src));

	/* Closing source sends WS Close frame so peer thread exits cleanly */
	vmedia_source_close_with_status(src, 1000U, "unmounted");
	assert(pthread_join(tid, NULL) == 0);
	assert(peer.requests_seen == 1U);
	close(fds[0]);
}

static void test_vmedia_ws_prefetch_and_seek(void)
{
	int fds[2];
	const size_t img_size = 700U * 1024U; /* 3 chunks: 256K + 256K + 188K */
	uint8_t *image = malloc(img_size);
	uint8_t *out = malloc(65536U);
	char err[128] = {0};
	struct ws_test_peer_ctx peer = {0};
	pthread_t tid;
	struct vmedia_source *src;

	assert(image != NULL && out != NULL);
	for (size_t i = 0; i < img_size; ++i)
		image[i] = (uint8_t)((i * 131U + 17U) & 0xFFU);

	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, fds) == 0);
	peer.fd = fds[0];
	peer.image = image;
	peer.image_len = img_size;
	assert(pthread_create(&tid, NULL, ws_browser_peer_thread, &peer) == 0);

	src = vmedia_source_open_ws(fds[1], img_size, err, sizeof(err));
	assert(src != NULL);
	assert(vmedia_source_send_ready(src, 0) == 0);

	/* Sequential scan across all 700 KiB in 64 KiB reads exercises 1-ahead prefetch */
	for (size_t off = 0; off < img_size; off += 65536U) {
		size_t want = img_size - off < 65536U ? img_size - off : 65536U;
		assert(vmedia_source_read(src, off, out, want) == 0);
		assert(memcmp(out, image + off, want) == 0);
	}
	/* Exactly 3 unique 256 KiB windows should have been fetched */
	assert(peer.requests_seen == 3U);

	/* Random seek back to start (triggers prefetch for 256 KiB), then idle collection */
	assert(vmedia_source_read(src, 123, out, 4096) == 0);
	assert(memcmp(out, image + 123, 4096) == 0);
	assert(vmedia_source_handle_idle(src) == 0);

	/* Now jump to the end (650 KiB) to test random seek with both slots populated */
	assert(vmedia_source_read(src, 650U * 1024U, out, 8192) == 0);
	assert(memcmp(out, image + 650U * 1024U, 8192) == 0);

	vmedia_source_close_with_status(src, 1000U, "unmounted");
	assert(pthread_join(tid, NULL) == 0);
	close(fds[0]);
	free(image);
	free(out);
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
	test_vmedia_ws_ro_source();
	test_vmedia_ws_prefetch_and_seek();
	puts("native-kvm protocol tests passed");
	return 0;
}
