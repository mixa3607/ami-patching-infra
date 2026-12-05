#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "vmedia_source.h"
#include "util.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

enum vmedia_source_kind {
	VMEDIA_SRC_FILE = 0,
	VMEDIA_SRC_HTTP = 1,
};

struct vmedia_source {
	enum vmedia_source_kind kind;
	uint64_t total_bytes;
	bool readonly;
	bool unlink_on_close;
	/* File backing */
	int file_fd;
	char file_path[512];
	/* HTTP backing */
	struct vmedia_http_url url;
	struct in_addr resolved_ip;
	int http_fd;
	uint8_t *cache;
	uint64_t cache_offset;
	size_t cache_len;
};

static void set_err(char *err, size_t err_size, const char *msg)
{
	if (err != NULL && err_size != 0)
		snprintf(err, err_size, "%s", msg);
}

int vmedia_parse_http_url(const char *url, struct vmedia_http_url *out)
{
	const char *p;
	const char *slash;
	const char *colon;
	size_t host_len;
	size_t path_len;
	unsigned long port = 80;

	if (url == NULL || out == NULL || strncasecmp(url, "http://", 7) != 0)
		return -1;
	for (p = url; *p != '\0'; ++p) {
		unsigned char c = (unsigned char)*p;
		if (c <= 0x20U || c >= 0x7FU)
			return -1;
	}
	p = url + 7;
	slash = strchr(p, '/');
	if (slash == NULL) {
		host_len = strlen(p);
		path_len = 1;
	} else {
		host_len = (size_t)(slash - p);
		path_len = strlen(slash);
	}
	if (host_len == 0 || path_len >= sizeof(out->path))
		return -1;

	colon = memchr(p, ':', host_len);
	if (colon != NULL) {
		char port_buf[16];
		char *end = NULL;
		size_t port_len = host_len - (size_t)(colon - p) - 1U;
		if (port_len == 0 || port_len >= sizeof(port_buf))
			return -1;
		memcpy(port_buf, colon + 1, port_len);
		port_buf[port_len] = '\0';
		port = strtoul(port_buf, &end, 10);
		if (end == NULL || *end != '\0' || port == 0 || port > 65535UL)
			return -1;
		host_len = (size_t)(colon - p);
	}
	if (host_len == 0 || host_len >= sizeof(out->host))
		return -1;

	memset(out, 0, sizeof(*out));
	memcpy(out->host, p, host_len);
	out->host[host_len] = '\0';
	out->port = (uint16_t)port;
	if (slash == NULL) {
		out->path[0] = '/';
		out->path[1] = '\0';
	} else {
		memcpy(out->path, slash, path_len + 1U);
	}
	return 0;
}

/* Static-glibc-safe IPv4 lookup: literal IP, /etc/hosts, then UDP DNS A-record. */
static int lookup_etc_hosts(const char *host, struct in_addr *out)
{
	FILE *fp = fopen("/etc/hosts", "r");
	char line[512];
	if (fp == NULL)
		return -1;
	while (fgets(line, sizeof(line), fp) != NULL) {
		char *comment = strchr(line, '#');
		char *save = NULL;
		char *ip_tok;
		char *name_tok;
		struct in_addr candidate;
		if (comment != NULL)
			*comment = '\0';
		ip_tok = strtok_r(line, " \t\r\n", &save);
		if (ip_tok == NULL || inet_pton(AF_INET, ip_tok, &candidate) != 1)
			continue;
		while ((name_tok = strtok_r(NULL, " \t\r\n", &save)) != NULL) {
			if (strcasecmp(name_tok, host) == 0) {
				*out = candidate;
				fclose(fp);
				return 0;
			}
		}
	}
	fclose(fp);
	return -1;
}

static size_t dns_skip_name(const uint8_t *pkt, size_t pkt_len, size_t pos)
{
	size_t jumps = 0;
	while (pos < pkt_len) {
		uint8_t len = pkt[pos];
		if (len == 0)
			return pos + 1U;
		if ((len & 0xC0U) == 0xC0U)
			return pos + 2U <= pkt_len ? pos + 2U : pkt_len + 1U;
		if (len > 63U || pos + 1U + len > pkt_len || ++jumps > 64U)
			return pkt_len + 1U;
		pos += 1U + len;
	}
	return pkt_len + 1U;
}

static int dns_query_a_server(struct in_addr ns, const char *host, struct in_addr *out)
{
	uint8_t query[512];
	uint8_t reply[512];
	size_t qlen = 12;
	const char *p = host;
	int fd;
	struct sockaddr_in addr;
	struct timeval tv = {.tv_sec = 3, .tv_usec = 0};
	ssize_t rlen;
	uint16_t ancount;
	size_t pos;

	memset(query, 0, sizeof(query));
	query[0] = 0x5A;
	query[1] = 0xA5;
	query[2] = 0x01; /* RD */
	query[5] = 0x01; /* QDCOUNT = 1 */
	while (*p != '\0') {
		const char *dot = strchr(p, '.');
		size_t label_len = dot != NULL ? (size_t)(dot - p) : strlen(p);
		if (label_len == 0 || label_len > 63U || qlen + 1U + label_len + 5U >= sizeof(query))
			return -1;
		query[qlen++] = (uint8_t)label_len;
		memcpy(query + qlen, p, label_len);
		qlen += label_len;
		if (dot == NULL)
			break;
		p = dot + 1;
	}
	query[qlen++] = 0x00;
	query[qlen++] = 0x00;
	query[qlen++] = 0x01; /* QTYPE = A */
	query[qlen++] = 0x00;
	query[qlen++] = 0x01; /* QCLASS = IN */

	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(53);
	addr.sin_addr = ns;
	if (sendto(fd, query, qlen, 0, (struct sockaddr *)&addr, sizeof(addr)) != (ssize_t)qlen) {
		close(fd);
		return -1;
	}
	rlen = recvfrom(fd, reply, sizeof(reply), 0, NULL, NULL);
	close(fd);
	if (rlen < 12 || reply[0] != 0x5A || reply[1] != 0xA5 || (reply[3] & 0x0FU) != 0)
		return -1;
	ancount = kvm_read_be16(reply + 6);
	pos = dns_skip_name(reply, (size_t)rlen, 12);
	if (pos + 4U > (size_t)rlen)
		return -1;
	pos += 4U; /* QTYPE + QCLASS */
	for (uint16_t i = 0; i < ancount; ++i) {
		uint16_t rtype;
		uint16_t rclass;
		uint16_t rdlen;
		pos = dns_skip_name(reply, (size_t)rlen, pos);
		if (pos + 10U > (size_t)rlen)
			return -1;
		rtype = kvm_read_be16(reply + pos);
		rclass = kvm_read_be16(reply + pos + 2);
		rdlen = kvm_read_be16(reply + pos + 8);
		pos += 10U;
		if (pos + rdlen > (size_t)rlen)
			return -1;
		if (rtype == 1U && rclass == 1U && rdlen == 4U) {
			memcpy(&out->s_addr, reply + pos, 4);
			return 0;
		}
		pos += rdlen;
	}
	return -1;
}

static int resolve_ipv4(const char *host, struct in_addr *out)
{
	FILE *fp;
	char line[256];
	if (inet_pton(AF_INET, host, out) == 1)
		return 0;
	if (lookup_etc_hosts(host, out) == 0)
		return 0;
	fp = fopen("/etc/resolv.conf", "r");
	if (fp == NULL)
		return -1;
	while (fgets(line, sizeof(line), fp) != NULL) {
		char *save = NULL;
		char *kw = strtok_r(line, " \t\r\n", &save);
		char *ip = strtok_r(NULL, " \t\r\n", &save);
		struct in_addr ns;
		if (kw != NULL && strcmp(kw, "nameserver") == 0 && ip != NULL &&
		    inet_pton(AF_INET, ip, &ns) == 1) {
			if (dns_query_a_server(ns, host, out) == 0) {
				fclose(fp);
				return 0;
			}
		}
	}
	fclose(fp);
	return -1;
}

static int http_connect(struct in_addr ip, uint16_t port)
{
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in addr;
	struct timeval tv = {.tv_sec = 10, .tv_usec = 0};
	int one = 1;
	int flags;

	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	addr.sin_addr = ip;

	flags = fcntl(fd, F_GETFL, 0);
	if (flags >= 0)
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		if (errno != EINPROGRESS) {
			close(fd);
			return -1;
		}
		struct pollfd pfd = {.fd = fd, .events = POLLOUT};
		int rc = poll(&pfd, 1, 5000);
		int err = 0;
		socklen_t err_len = sizeof(err);
		if (rc <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &err_len) < 0 || err != 0) {
			close(fd);
			return -1;
		}
	}
	if (flags >= 0)
		fcntl(fd, F_SETFL, flags);
	return fd;
}

static int recv_exact(int fd, uint8_t *buf, size_t len)
{
	size_t got = 0;
	while (got < len) {
		ssize_t n = recv(fd, buf + got, len - got, 0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		got += (size_t)n;
	}
	return 0;
}

struct http_resp_info {
	int status;
	bool has_content_length;
	uint64_t content_length;
	bool has_content_range_total;
	uint64_t content_range_total;
	bool connection_close;
	char location[768];
};

static int http_read_headers(int fd, struct http_resp_info *info,
	uint8_t *extra_buf, size_t extra_cap, size_t *extra_len)
{
	char hdr[4096];
	size_t used = 0;
	char *end = NULL;
	char *line;

	memset(info, 0, sizeof(*info));
	*extra_len = 0;

	while (used + 1U < sizeof(hdr)) {
		ssize_t n = recv(fd, hdr + used, sizeof(hdr) - 1U - used, 0);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		used += (size_t)n;
		hdr[used] = '\0';
		end = strstr(hdr, "\r\n\r\n");
		if (end != NULL)
			break;
	}
	if (end == NULL)
		return -1;
	if (sscanf(hdr, "HTTP/%*u.%*u %d", &info->status) != 1)
		return -1;

	line = strstr(hdr, "\r\n");
	while (line != NULL && line < end) {
		char *next;
		line += 2;
		if (line >= end)
			break;
		next = strstr(line, "\r\n");
		if (next == NULL || next > end)
			break;
		*next = '\0';
		if (strncasecmp(line, "Content-Length:", 15) == 0) {
			const char *p = line + 15;
			char *e = NULL;
			while (*p == ' ' || *p == '\t')
				p++;
			errno = 0;
			info->content_length = strtoull(p, &e, 10);
			if (errno == 0 && e != p)
				info->has_content_length = true;
		} else if (strncasecmp(line, "Content-Range:", 14) == 0) {
			const char *slash = strchr(line + 14, '/');
			if (slash != NULL && slash[1] >= '0' && slash[1] <= '9') {
				char *e = NULL;
				errno = 0;
				info->content_range_total = strtoull(slash + 1, &e, 10);
				if (errno == 0 && e != slash + 1)
					info->has_content_range_total = true;
			}
		} else if (strncasecmp(line, "Connection:", 11) == 0) {
			if (strcasestr(line + 11, "close") != NULL)
				info->connection_close = true;
		} else if (strncasecmp(line, "Location:", 9) == 0) {
			const char *p = line + 9;
			while (*p == ' ' || *p == '\t')
				p++;
			snprintf(info->location, sizeof(info->location), "%s", p);
		}
		line = next;
	}

	{
		size_t body_off = (size_t)(end + 4 - hdr);
		size_t leftover = used - body_off;
		if (leftover > extra_cap)
			return -1;
		if (leftover > 0 && extra_buf != NULL)
			memcpy(extra_buf, hdr + body_off, leftover);
		*extra_len = leftover;
	}
	return 0;
}

static int http_fetch_range_once(struct vmedia_source *src, uint64_t offset, uint8_t *buf, size_t len)
{
	char req[1024];
	int req_len;
	struct http_resp_info info;
	size_t extra_len = 0;

	if (len == 0)
		return 0;
	if (src->http_fd < 0) {
		src->http_fd = http_connect(src->resolved_ip, src->url.port);
		if (src->http_fd < 0)
			return -1;
	}

	req_len = snprintf(req, sizeof(req),
		"GET %s HTTP/1.1\r\n"
		"Host: %s:%u\r\n"
		"Range: bytes=%llu-%llu\r\n"
		"Connection: keep-alive\r\n"
		"User-Agent: native-kvm-vmedia/1\r\n\r\n",
		src->url.path, src->url.host, (unsigned)src->url.port,
		(unsigned long long)offset, (unsigned long long)(offset + len - 1U));
	if (req_len < 0 || (size_t)req_len >= sizeof(req))
		return -1;
	if (kvm_send_all(src->http_fd, req, (size_t)req_len) < 0)
		goto fail;
	if (http_read_headers(src->http_fd, &info, buf, len, &extra_len) < 0)
		goto fail;
	if (info.status != 206 && !(info.status == 200 && offset == 0 && info.content_length == len))
		goto fail;
	if (info.has_content_length && info.content_length != len)
		goto fail;
	if (extra_len < len && recv_exact(src->http_fd, buf + extra_len, len - extra_len) < 0)
		goto fail;
	if (info.connection_close) {
		close(src->http_fd);
		src->http_fd = -1;
	}
	return 0;

fail:
	if (src->http_fd >= 0) {
		close(src->http_fd);
		src->http_fd = -1;
	}
	return -1;
}

static int http_fetch_range(struct vmedia_source *src, uint64_t offset, uint8_t *buf, size_t len)
{
	for (int attempt = 0; attempt < 2; ++attempt) {
		if (http_fetch_range_once(src, offset, buf, len) == 0)
			return 0;
	}
	return -1;
}

struct vmedia_source *vmedia_source_open_http(const char *url, char *err, size_t err_size)
{
	struct vmedia_source *src;
	char current_url[768];
	int redirects = 0;

	if (url == NULL || strlen(url) >= sizeof(current_url)) {
		set_err(err, err_size, "invalid URL");
		return NULL;
	}
	snprintf(current_url, sizeof(current_url), "%s", url);

	src = calloc(1, sizeof(*src));
	if (src == NULL) {
		set_err(err, err_size, "out of memory");
		return NULL;
	}
	src->kind = VMEDIA_SRC_HTTP;
	src->readonly = true;
	src->file_fd = -1;
	src->http_fd = -1;
	src->cache = malloc(VMEDIA_HTTP_CACHE_SIZE);
	if (src->cache == NULL) {
		free(src);
		set_err(err, err_size, "out of memory");
		return NULL;
	}

	for (;;) {
		char req[1024];
		int req_len;
		struct http_resp_info info;
		uint8_t byte0[16];
		size_t extra_len = 0;

		if (vmedia_parse_http_url(current_url, &src->url) < 0) {
			set_err(err, err_size, "only http://host[:port]/path URLs are supported");
			goto fail;
		}
		if (resolve_ipv4(src->url.host, &src->resolved_ip) < 0) {
			set_err(err, err_size, "DNS/host resolution failed");
			goto fail;
		}
		src->http_fd = http_connect(src->resolved_ip, src->url.port);
		if (src->http_fd < 0) {
			set_err(err, err_size, "cannot connect to HTTP server");
			goto fail;
		}

		/* Probe with 1-byte Range GET: simultaneously verifies Range support and total size! */
		req_len = snprintf(req, sizeof(req),
			"GET %s HTTP/1.1\r\n"
			"Host: %s:%u\r\n"
			"Range: bytes=0-0\r\n"
			"Connection: keep-alive\r\n"
			"User-Agent: native-kvm-vmedia/1\r\n\r\n",
			src->url.path, src->url.host, (unsigned)src->url.port);
		if (req_len < 0 || (size_t)req_len >= sizeof(req) ||
		    kvm_send_all(src->http_fd, req, (size_t)req_len) < 0 ||
		    http_read_headers(src->http_fd, &info, byte0, sizeof(byte0), &extra_len) < 0) {
			set_err(err, err_size, "HTTP probe failed");
			goto fail;
		}
		if ((info.status == 301 || info.status == 302 || info.status == 307 || info.status == 308) &&
		    info.location[0] != '\0' && redirects < 3) {
			close(src->http_fd);
			src->http_fd = -1;
			snprintf(current_url, sizeof(current_url), "%s", info.location);
			redirects++;
			continue;
		}
		if (info.status != 206 || !info.has_content_range_total || info.content_range_total == 0) {
			if (info.status == 200)
				set_err(err, err_size, "HTTP server does not support Range requests");
			else if (info.status == 404)
				set_err(err, err_size, "HTTP 404 Not Found");
			else
				set_err(err, err_size, "HTTP server rejected Range probe");
			goto fail;
		}
		/* Drain the 1 probed byte so keep-alive connection stays synchronized */
		if (info.has_content_length && info.content_length > extra_len) {
			size_t rem = (size_t)(info.content_length - extra_len);
			if (rem > sizeof(byte0) || recv_exact(src->http_fd, byte0, rem) < 0) {
				close(src->http_fd);
				src->http_fd = -1;
			}
		}
		if (info.connection_close && src->http_fd >= 0) {
			close(src->http_fd);
			src->http_fd = -1;
		}
		src->total_bytes = info.content_range_total;
		return src;
	}

fail:
	vmedia_source_close(src);
	return NULL;
}

struct vmedia_source *vmedia_source_open_file(const char *path, bool readonly, bool unlink_on_close,
	char *err, size_t err_size)
{
	struct vmedia_source *src;
	struct stat st;
	int fd = -1;
	bool actual_ro = readonly;

	if (path == NULL || path[0] != '/' || strlen(path) >= sizeof(src->file_path)) {
		set_err(err, err_size, "invalid local file path");
		return NULL;
	}
	if (!readonly) {
		fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0 && (errno == EACCES || errno == EROFS))
			actual_ro = true;
	}
	if (fd < 0)
		fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		set_err(err, err_size, strerror(errno));
		return NULL;
	}
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0) {
		close(fd);
		set_err(err, err_size, "file is missing, empty, or not a regular file");
		return NULL;
	}
	src = calloc(1, sizeof(*src));
	if (src == NULL) {
		close(fd);
		set_err(err, err_size, "out of memory");
		return NULL;
	}
	src->kind = VMEDIA_SRC_FILE;
	src->total_bytes = (uint64_t)st.st_size;
	src->readonly = actual_ro;
	src->unlink_on_close = unlink_on_close;
	src->file_fd = fd;
	src->http_fd = -1;
	snprintf(src->file_path, sizeof(src->file_path), "%s", path);
	return src;
}

void vmedia_source_close(struct vmedia_source *src)
{
	if (src == NULL)
		return;
	if (src->http_fd >= 0)
		close(src->http_fd);
	if (src->file_fd >= 0)
		close(src->file_fd);
	if (src->unlink_on_close && src->file_path[0] != '\0')
		unlink(src->file_path);
	free(src->cache);
	free(src);
}

uint64_t vmedia_source_size(const struct vmedia_source *src)
{
	return src != NULL ? src->total_bytes : 0;
}

bool vmedia_source_is_readonly(const struct vmedia_source *src)
{
	return src == NULL || src->readonly;
}

int vmedia_source_read(void *ctx, uint64_t offset, uint8_t *buf, size_t len)
{
	struct vmedia_source *src = ctx;
	size_t done = 0;

	if (src == NULL || offset > src->total_bytes)
		return -1;
	if (len == 0)
		return 0;

	/* Zero-pad any read extending slightly past EOF (e.g. unaligned trailing block) */
	size_t avail = len;
	if (offset + len > src->total_bytes) {
		avail = (size_t)(src->total_bytes - offset);
		memset(buf + avail, 0, len - avail);
	}
	if (avail == 0)
		return 0;

	if (src->kind == VMEDIA_SRC_FILE) {
		while (done < avail) {
			ssize_t n = pread(src->file_fd, buf + done, avail - done, (off_t)(offset + done));
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				return -1;
			done += (size_t)n;
		}
		return 0;
	}

	/* HTTP Range source with 256 KiB read-ahead cache */
	while (done < avail) {
		uint64_t cur = offset + done;
		size_t rem = avail - done;
		if (src->cache_len > 0 && cur >= src->cache_offset && cur < src->cache_offset + src->cache_len) {
			size_t c_off = (size_t)(cur - src->cache_offset);
			size_t c_avail = src->cache_len - c_off;
			size_t take = rem < c_avail ? rem : c_avail;
			memcpy(buf + done, src->cache + c_off, take);
			done += take;
			continue;
		}
		/* Refill read-ahead window aligned to 4 KiB */
		uint64_t win_off = cur & ~4095ULL;
		size_t win_len = VMEDIA_HTTP_CACHE_SIZE;
		if (win_off + win_len > src->total_bytes)
			win_len = (size_t)(src->total_bytes - win_off);
		if (win_len < (size_t)(cur - win_off) + 1U) {
			win_off = cur;
			win_len = rem;
		}
		if (http_fetch_range(src, win_off, src->cache, win_len) < 0) {
			src->cache_len = 0;
			return -1;
		}
		src->cache_offset = win_off;
		src->cache_len = win_len;
	}
	return 0;
}

int vmedia_source_write(void *ctx, uint64_t offset, const uint8_t *buf, size_t len)
{
	struct vmedia_source *src = ctx;
	size_t done = 0;

	if (src == NULL || src->kind != VMEDIA_SRC_FILE || src->readonly)
		return -1;
	if (offset > src->total_bytes || len > src->total_bytes - offset)
		return -1;
	while (done < len) {
		ssize_t n = pwrite(src->file_fd, buf + done, len - done, (off_t)(offset + done));
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		done += (size_t)n;
	}
	return 0;
}
