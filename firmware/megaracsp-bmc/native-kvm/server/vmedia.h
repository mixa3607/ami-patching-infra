#ifndef KVM_VMEDIA_H
#define KVM_VMEDIA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VMEDIA_UPLOAD_DIR "/var/tmp/native-vmedia"
#define VMEDIA_UPLOAD_MAX_BYTES (32U * 1024U * 1024U)

enum vmedia_drive_id {
	VMEDIA_DRIVE_CD = 0,
	VMEDIA_DRIVE_HD = 1,
	VMEDIA_DRIVE_COUNT = 2,
};

int vmedia_init(void);
void vmedia_shutdown(void);

int vmedia_parse_drive(const char *name, enum vmedia_drive_id *out);
int vmedia_mount(enum vmedia_drive_id drive, const char *source_spec, bool readonly,
	char *err, size_t err_size);
int vmedia_mount_uploaded(enum vmedia_drive_id drive, const char *tmp_path, const char *display_name,
	bool readonly, char *err, size_t err_size);
int vmedia_mount_ws(enum vmedia_drive_id drive, int ws_fd, uint64_t total_bytes, const char *display_name,
	char *err, size_t err_size);
int vmedia_unmount(enum vmedia_drive_id drive);
int vmedia_format_status_json(char *buf, size_t size);

#endif
