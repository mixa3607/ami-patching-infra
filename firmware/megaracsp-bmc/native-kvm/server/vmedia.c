#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include "vmedia.h"
#include "util.h"
#include "vmedia_scsi.h"
#include "vmedia_source.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define VMEDIA_CD_PORT 5120U
#define VMEDIA_HD_PORT 5123U

struct vmedia_slot {
	enum vmedia_drive_id drive;
	uint16_t tcp_port;
	bool is_cdrom;
	pthread_mutex_t lock;
	bool mounted;
	bool thread_running;
	pthread_t thread;
	int sock_fd;
	int stop_pipe[2];
	int usb_slot;
	struct vmedia_source *source;
	struct vmedia_block_device dev;
	char source_label[512];
	char last_error[160];
};

static struct vmedia_slot slots[VMEDIA_DRIVE_COUNT];
static bool vmedia_initialized;

static uint32_t read_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int connect_local_iusb(uint16_t port)
{
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in addr;
	struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
	int one = 1;

	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

	memset(&addr, 0, sizeof(addr));
	addr.sin_family = AF_INET;
	addr.sin_port = htons(port);
	addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int recv_iusb_packet_poll(int sock_fd, int stop_fd, int watch_fd,
	uint8_t *buf, size_t cap, size_t *out_len)
{
	size_t got = 0;
	uint32_t data_pkt_len = 0;
	size_t target = IUSB_HEADER_SIZE;

	while (got < target) {
		struct pollfd pfds[3];
		nfds_t nfds = 0;
		int stop_idx = -1;
		int watch_idx = -1;
		int rc;

		pfds[nfds].fd = sock_fd;
		pfds[nfds].events = POLLIN;
		pfds[nfds].revents = 0;
		nfds++;
		if (stop_fd >= 0) {
			stop_idx = (int)nfds;
			pfds[nfds].fd = stop_fd;
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}
		if (watch_fd >= 0 && got == 0) {
			watch_idx = (int)nfds;
			pfds[nfds].fd = watch_fd;
			pfds[nfds].events = POLLIN;
			pfds[nfds].revents = 0;
			nfds++;
		}
		rc = poll(pfds, nfds, 1000);
		if (rc < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (rc == 0) {
			if (kvm_stopping)
				return 1;
			continue;
		}
		if (stop_idx >= 0 && (pfds[stop_idx].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
			return 1;
		if (watch_idx >= 0 && (pfds[watch_idx].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0)
			return 2;
		if ((pfds[0].revents & (POLLERR | POLLNVAL)) != 0)
			return -1;
		if ((pfds[0].revents & (POLLIN | POLLHUP)) != 0) {
			ssize_t n = recv(sock_fd, buf + got, target - got, 0);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				return -1;
			got += (size_t)n;
			if (got == IUSB_HEADER_SIZE && target == IUSB_HEADER_SIZE) {
				if (memcmp(buf, IUSB_SIGNATURE, 8) != 0)
					return -1;
				data_pkt_len = read_le32(buf + 12);
				if ((size_t)data_pkt_len > cap - IUSB_HEADER_SIZE)
					return -1;
				target = IUSB_HEADER_SIZE + (size_t)data_pkt_len;
			}
		}
	}
	*out_len = target;
	return 0;
}

static void *vmedia_worker(void *arg)
{
	struct vmedia_slot *slot = arg;
	uint8_t *req = malloc(IUSB_MAX_PACKET_SIZE);
	uint8_t *resp = malloc(IUSB_MAX_PACKET_SIZE);
	int sock_fd;
	int stop_fd;
	uint8_t usb_instance;
	const char *disconnect_reason = NULL;
	struct vmedia_source *local_source;
	struct vmedia_block_device local_dev;

	pthread_mutex_lock(&slot->lock);
	sock_fd = slot->sock_fd;
	stop_fd = slot->stop_pipe[0];
	usb_instance = (uint8_t)slot->usb_slot;
	local_source = slot->source;
	local_dev = slot->dev;
	pthread_mutex_unlock(&slot->lock);

	if (req == NULL || resp == NULL) {
		disconnect_reason = "out of memory";
		goto out;
	}
	if (vmedia_source_send_ready(local_source, (int)usb_instance) < 0) {
		disconnect_reason = "browser disconnected";
		goto out;
	}

	kvm_log("vmedia[%s]: mounted '%s' (%llu bytes, usb_slot=%u, %s)",
		slot->is_cdrom ? "cd" : "hd", slot->source_label,
		(unsigned long long)local_dev.total_bytes, (unsigned)usb_instance,
		local_dev.readonly ? "ro" : "rw");

	for (;;) {
		size_t req_len = 0;
		size_t resp_len = 0;
		enum vmedia_scsi_action action;
		int watch_fd = vmedia_source_watch_fd(local_source);
		int rc = recv_iusb_packet_poll(sock_fd, stop_fd, watch_fd, req, IUSB_MAX_PACKET_SIZE, &req_len);
		if (rc == 1) {
			/* Local unmount or server shutdown requested */
			break;
		}
		if (rc == 2) {
			if (vmedia_source_handle_idle(local_source) < 0) {
				disconnect_reason = "browser disconnected";
				break;
			}
			continue;
		}
		if (rc < 0) {
			disconnect_reason = "connection closed by media server";
			break;
		}
		action = vmedia_handle_scsi_packet(&local_dev, usb_instance,
			req, req_len, resp, IUSB_MAX_PACKET_SIZE, &resp_len);
		if (local_dev.bytes_read != slot->dev.bytes_read ||
		    local_dev.bytes_written != slot->dev.bytes_written) {
			pthread_mutex_lock(&slot->lock);
			slot->dev.bytes_read = local_dev.bytes_read;
			slot->dev.bytes_written = local_dev.bytes_written;
			pthread_mutex_unlock(&slot->lock);
		}
		if (action == VMEDIA_SCSI_DISCONNECT) {
			disconnect_reason = "disconnected by media server";
			break;
		}
		if (resp_len > 0 && kvm_send_all(sock_fd, resp, resp_len) < 0) {
			disconnect_reason = "failed sending iUSB response";
			break;
		}
		if (action == VMEDIA_SCSI_EJECTED) {
			disconnect_reason = "ejected by host";
			break;
		}
		if (vmedia_source_is_disconnected(local_source)) {
			disconnect_reason = "browser disconnected";
			break;
		}
	}

out:
	free(req);
	free(resp);

	pthread_mutex_lock(&slot->lock);
	if (slot->sock_fd >= 0) {
		shutdown(slot->sock_fd, SHUT_RDWR);
		close(slot->sock_fd);
		slot->sock_fd = -1;
	}
	vmedia_source_close_with_status(slot->source, 1000U,
		disconnect_reason != NULL ? disconnect_reason : "unmounted");
	slot->source = NULL;
	slot->mounted = false;
	slot->usb_slot = -1;
	slot->dev.total_bytes = 0;
	slot->source_label[0] = '\0';
	if (disconnect_reason != NULL)
		snprintf(slot->last_error, sizeof(slot->last_error), "%s", disconnect_reason);
	pthread_mutex_unlock(&slot->lock);

	kvm_log("vmedia[%s]: unmounted%s%s",
		slot->is_cdrom ? "cd" : "hd",
		disconnect_reason != NULL ? " (" : "",
		disconnect_reason != NULL ? disconnect_reason : "");
	return NULL;
}

static void stop_slot_locked_release(struct vmedia_slot *slot)
{
	pthread_t tid;
	bool join_needed = false;

	if (slot->thread_running) {
		if (slot->stop_pipe[1] >= 0) {
			char byte = 1;
			ssize_t ignored = write(slot->stop_pipe[1], &byte, 1);
			(void)ignored;
		}
		vmedia_source_abort(slot->source);
		tid = slot->thread;
		join_needed = true;
	}
	pthread_mutex_unlock(&slot->lock);

	if (join_needed)
		pthread_join(tid, NULL);

	pthread_mutex_lock(&slot->lock);
	slot->thread_running = false;
	if (slot->stop_pipe[0] >= 0) {
		close(slot->stop_pipe[0]);
		slot->stop_pipe[0] = -1;
	}
	if (slot->stop_pipe[1] >= 0) {
		close(slot->stop_pipe[1]);
		slot->stop_pipe[1] = -1;
	}
	if (slot->sock_fd >= 0) {
		close(slot->sock_fd);
		slot->sock_fd = -1;
	}
	if (slot->source != NULL) {
		vmedia_source_close(slot->source);
		slot->source = NULL;
	}
	slot->mounted = false;
	slot->usb_slot = -1;
	slot->source_label[0] = '\0';
	slot->dev.total_bytes = 0;
	slot->dev.bytes_read = 0;
	slot->dev.bytes_written = 0;
}

int vmedia_init(void)
{
	if (vmedia_initialized)
		return 0;
	memset(slots, 0, sizeof(slots));
	for (int i = 0; i < VMEDIA_DRIVE_COUNT; ++i) {
		slots[i].drive = (enum vmedia_drive_id)i;
		slots[i].is_cdrom = (i == VMEDIA_DRIVE_CD);
		slots[i].tcp_port = i == VMEDIA_DRIVE_CD ? VMEDIA_CD_PORT : VMEDIA_HD_PORT;
		slots[i].sock_fd = -1;
		slots[i].stop_pipe[0] = -1;
		slots[i].stop_pipe[1] = -1;
		slots[i].usb_slot = -1;
		pthread_mutex_init(&slots[i].lock, NULL);
	}
	mkdir(VMEDIA_UPLOAD_DIR, 0700);
	vmedia_initialized = true;
	return 0;
}

void vmedia_shutdown(void)
{
	if (!vmedia_initialized)
		return;
	for (int i = 0; i < VMEDIA_DRIVE_COUNT; ++i) {
		pthread_mutex_lock(&slots[i].lock);
		stop_slot_locked_release(&slots[i]);
		pthread_mutex_unlock(&slots[i].lock);
		pthread_mutex_destroy(&slots[i].lock);
	}
	vmedia_initialized = false;
}

int vmedia_parse_drive(const char *name, enum vmedia_drive_id *out)
{
	if (name == NULL || out == NULL)
		return -1;
	if (strcasecmp(name, "cd") == 0) {
		*out = VMEDIA_DRIVE_CD;
		return 0;
	}
	if (strcasecmp(name, "hd") == 0) {
		*out = VMEDIA_DRIVE_HD;
		return 0;
	}
	return -1;
}

static int mount_with_source(enum vmedia_drive_id drive, struct vmedia_source *source,
	const char *label, char *err, size_t err_size)
{
	struct vmedia_slot *slot;
	uint8_t auth_pkt[IUSB_AUTH_PACKET_SIZE];
	uint8_t ack_pkt[256];
	size_t ack_len = 0;
	uint8_t ack_status = 0;
	uint8_t usb_instance = 0;
	int sock_fd = -1;
	int pipe_fds[2] = {-1, -1};

	if (!vmedia_initialized || drive >= VMEDIA_DRIVE_COUNT || source == NULL) {
		const char *msg = "virtual media not initialized";
		vmedia_source_close_with_status(source, 1011U, msg);
		if (err != NULL && err_size != 0)
			snprintf(err, err_size, "%s", msg);
		return -1;
	}
	slot = &slots[drive];

	/* Stop any existing session on this drive first */
	pthread_mutex_lock(&slot->lock);
	stop_slot_locked_release(slot);
	pthread_mutex_unlock(&slot->lock);

	sock_fd = connect_local_iusb(slot->tcp_port);
	if (sock_fd < 0) {
		char msg[160];
		snprintf(msg, sizeof(msg), "cannot connect to local %s server on 127.0.0.1:%u",
			slot->is_cdrom ? "cdserverapp" : "hdserverapp", (unsigned)slot->tcp_port);
		vmedia_source_close_with_status(source, 1011U, msg);
		if (err != NULL && err_size != 0)
			snprintf(err, err_size, "%s", msg);
		return -1;
	}

	iusb_build_local_auth(auth_pkt);
	if (kvm_send_all(sock_fd, auth_pkt, sizeof(auth_pkt)) < 0 ||
	    recv_iusb_packet_poll(sock_fd, -1, -1, ack_pkt, sizeof(ack_pkt), &ack_len) != 0 ||
	    iusb_parse_auth_ack(ack_pkt, ack_len, &ack_status, &usb_instance) < 0 ||
	    ack_status != IUSB_AUTH_ACCEPTED) {
		char msg[160];
		snprintf(msg, sizeof(msg), "iUSB auth rejected by %s (status=%u)",
			slot->is_cdrom ? "cdserverapp" : "hdserverapp", (unsigned)ack_status);
		close(sock_fd);
		vmedia_source_close_with_status(source, 1011U, msg);
		if (err != NULL && err_size != 0)
			snprintf(err, err_size, "%s", msg);
		return -1;
	}

	if (pipe2(pipe_fds, O_CLOEXEC | O_NONBLOCK) < 0) {
		const char *msg = "pipe creation failed";
		close(sock_fd);
		vmedia_source_close_with_status(source, 1011U, msg);
		if (err != NULL && err_size != 0)
			snprintf(err, err_size, "%s", msg);
		return -1;
	}

	pthread_mutex_lock(&slot->lock);
	slot->sock_fd = sock_fd;
	slot->stop_pipe[0] = pipe_fds[0];
	slot->stop_pipe[1] = pipe_fds[1];
	slot->usb_slot = (int)usb_instance;
	slot->source = source;
	slot->mounted = true;
	slot->last_error[0] = '\0';
	snprintf(slot->source_label, sizeof(slot->source_label), "%s", label != NULL ? label : "");

	memset(&slot->dev, 0, sizeof(slot->dev));
	slot->dev.ctx = source;
	slot->dev.total_bytes = vmedia_source_size(source);
	slot->dev.block_size = slot->is_cdrom ? 2048U : 512U;
	slot->dev.is_cdrom = slot->is_cdrom;
	slot->dev.readonly = slot->is_cdrom || vmedia_source_is_readonly(source);
	slot->dev.media_changed = true;
	slot->dev.read_at = vmedia_source_read;
	slot->dev.write_at = slot->dev.readonly ? NULL : vmedia_source_write;

	if (pthread_create(&slot->thread, NULL, vmedia_worker, slot) != 0) {
		slot->mounted = false;
		slot->usb_slot = -1;
		close(slot->stop_pipe[0]);
		close(slot->stop_pipe[1]);
		slot->stop_pipe[0] = -1;
		slot->stop_pipe[1] = -1;
		close(slot->sock_fd);
		slot->sock_fd = -1;
		vmedia_source_close_with_status(slot->source, 1011U, "failed to start vmedia worker thread");
		slot->source = NULL;
		pthread_mutex_unlock(&slot->lock);
		if (err != NULL && err_size != 0)
			snprintf(err, err_size, "failed to start vmedia worker thread");
		return -1;
	}
	slot->thread_running = true;
	pthread_mutex_unlock(&slot->lock);
	return 0;
}

int vmedia_mount(enum vmedia_drive_id drive, const char *source_spec, bool readonly,
	char *err, size_t err_size)
{
	struct vmedia_source *source;
	bool effective_ro = (drive == VMEDIA_DRIVE_CD) ? true : readonly;

	if (source_spec == NULL || source_spec[0] == '\0') {
		if (err != NULL && err_size != 0)
			snprintf(err, err_size, "source URL or path is required");
		return -1;
	}
	if (strncasecmp(source_spec, "http://", 7) == 0) {
		source = vmedia_source_open_http(source_spec, err, err_size);
	} else if (source_spec[0] == '/') {
		source = vmedia_source_open_file(source_spec, effective_ro, false, err, err_size);
	} else {
		if (err != NULL && err_size != 0)
			snprintf(err, err_size, "source must be an http:// URL or absolute /path");
		return -1;
	}
	if (source == NULL)
		return -1;
	return mount_with_source(drive, source, source_spec, err, err_size);
}

int vmedia_mount_uploaded(enum vmedia_drive_id drive, const char *tmp_path, const char *display_name,
	bool readonly, char *err, size_t err_size)
{
	bool effective_ro = (drive == VMEDIA_DRIVE_CD) ? true : readonly;
	struct vmedia_source *source = vmedia_source_open_file(tmp_path, effective_ro, true, err, err_size);
	char label[512];
	if (source == NULL) {
		unlink(tmp_path);
		return -1;
	}
	snprintf(label, sizeof(label), "upload:%s",
		(display_name != NULL && display_name[0] != '\0') ? display_name : "image");
	return mount_with_source(drive, source, label, err, err_size);
}

int vmedia_mount_ws(enum vmedia_drive_id drive, int ws_fd, uint64_t total_bytes, const char *display_name,
	char *err, size_t err_size)
{
	struct vmedia_source *source = vmedia_source_open_ws(ws_fd, total_bytes, err, err_size);
	char label[512];
	if (source == NULL)
		return -1;
	snprintf(label, sizeof(label), "browser:%s",
		(display_name != NULL && display_name[0] != '\0') ? display_name : "image");
	return mount_with_source(drive, source, label, err, err_size);
}

int vmedia_unmount(enum vmedia_drive_id drive)
{
	if (!vmedia_initialized || drive >= VMEDIA_DRIVE_COUNT)
		return -1;
	pthread_mutex_lock(&slots[drive].lock);
	slots[drive].last_error[0] = '\0';
	stop_slot_locked_release(&slots[drive]);
	pthread_mutex_unlock(&slots[drive].lock);
	return 0;
}

static size_t append_json_escaped(char *buf, size_t size, size_t pos, const char *text)
{
	if (pos < size)
		buf[pos++] = '"';
	for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ++p) {
		if (*p == '"' || *p == '\\') {
			if (pos + 2U < size) {
				buf[pos++] = '\\';
				buf[pos++] = (char)*p;
			}
		} else if (*p >= 0x20U) {
			if (pos + 1U < size)
				buf[pos++] = (char)*p;
		}
	}
	if (pos < size)
		buf[pos++] = '"';
	if (pos < size)
		buf[pos] = '\0';
	return pos;
}

int vmedia_format_status_json(char *buf, size_t size)
{
	static const char *const names[VMEDIA_DRIVE_COUNT] = {"cd", "hd"};
	size_t pos = 0;

	if (buf == NULL || size < 64U)
		return -1;
	pos += (size_t)snprintf(buf + pos, size - pos, "{\"drives\":{");
	for (int i = 0; i < VMEDIA_DRIVE_COUNT; ++i) {
		struct vmedia_slot *s = &slots[i];
		bool mounted = false;
		int usb_slot = -1;
		uint64_t total_bytes = 0;
		bool readonly = true;
		uint64_t bytes_read = 0;
		uint64_t bytes_written = 0;
		char label[512] = {0};
		char err[160] = {0};

		if (vmedia_initialized) {
			pthread_mutex_lock(&s->lock);
			mounted = s->mounted;
			usb_slot = s->usb_slot;
			total_bytes = s->dev.total_bytes;
			readonly = s->dev.readonly;
			bytes_read = s->dev.bytes_read;
			bytes_written = s->dev.bytes_written;
			snprintf(label, sizeof(label), "%s", s->source_label);
			snprintf(err, sizeof(err), "%s", s->last_error);
			pthread_mutex_unlock(&s->lock);
		}
		if (pos + 128U >= size)
			return -1;
		pos += (size_t)snprintf(buf + pos, size - pos,
			"%s\"%s\":{\"mounted\":%s,\"usb_slot\":%d,\"size_bytes\":%llu,"
			"\"readonly\":%s,\"bytes_read\":%llu,\"bytes_written\":%llu,\"source\":",
			i == 0 ? "" : ",", names[i],
			mounted ? "true" : "false", usb_slot,
			(unsigned long long)total_bytes,
			readonly ? "true" : "false",
			(unsigned long long)bytes_read,
			(unsigned long long)bytes_written);
		pos = append_json_escaped(buf, size, pos, label);
		if (pos + 32U >= size)
			return -1;
		pos += (size_t)snprintf(buf + pos, size - pos, ",\"error\":");
		pos = append_json_escaped(buf, size, pos, err);
		if (pos + 4U >= size)
			return -1;
		buf[pos++] = '}';
	}
	if (pos + 4U >= size)
		return -1;
	buf[pos++] = '}';
	buf[pos++] = '}';
	buf[pos++] = '\n';
	buf[pos] = '\0';
	return (int)pos;
}
