#define _GNU_SOURCE
#include "util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

volatile sig_atomic_t kvm_stopping;

void kvm_log(const char *format, ...)
{
	va_list args;
	va_start(args, format);
	vfprintf(stderr, format, args);
	fputc('\n', stderr);
	va_end(args);
}

int kvm_write_all_fd(int fd, const void *buffer, size_t length)
{
	const uint8_t *data = buffer;
	while (length != 0) {
		ssize_t done = write(fd, data, length);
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

int kvm_send_all(int fd, const void *buffer, size_t length)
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

int kvm_write_unsigned_setting(const char *path, unsigned value)
{
	char text[16];
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	int result;
	int length;
	if (fd < 0)
		return -1;
	length = snprintf(text, sizeof(text), "%u\n", value);
	if (length < 0 || (size_t)length >= sizeof(text)) {
		close(fd);
		errno = EINVAL;
		return -1;
	}
	result = kvm_write_all_fd(fd, text, (size_t)length);
	if (close(fd) < 0 && result == 0)
		result = -1;
	return result;
}
