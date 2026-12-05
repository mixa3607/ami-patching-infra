#ifndef KVM_UTIL_H
#define KVM_UTIL_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

extern volatile sig_atomic_t kvm_stopping;

void kvm_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
int kvm_write_all_fd(int fd, const void *buffer, size_t length);
int kvm_send_all(int fd, const void *buffer, size_t length);
int kvm_write_unsigned_setting(const char *path, unsigned value);

static inline uint16_t kvm_read_be16(const uint8_t *bytes)
{
	return (uint16_t)(((uint16_t)bytes[0] << 8) | bytes[1]);
}

static inline uint32_t kvm_read_be32(const uint8_t *bytes)
{
	return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
		((uint32_t)bytes[2] << 8) | bytes[3];
}

static inline void kvm_put_be16(uint8_t *bytes, uint16_t value)
{
	bytes[0] = (uint8_t)(value >> 8);
	bytes[1] = (uint8_t)value;
}

static inline void kvm_put_be32(uint8_t *bytes, uint32_t value)
{
	bytes[0] = (uint8_t)(value >> 24);
	bytes[1] = (uint8_t)(value >> 16);
	bytes[2] = (uint8_t)(value >> 8);
	bytes[3] = (uint8_t)value;
}

#endif
