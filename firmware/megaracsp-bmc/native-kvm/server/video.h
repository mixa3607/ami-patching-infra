#ifndef KVM_VIDEO_H
#define KVM_VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct capture_frame {
	uint8_t *jpeg;
	size_t jpeg_size;
	uint16_t framebuffer_width;
	uint16_t framebuffer_height;
	uint16_t x;
	uint16_t y;
	uint16_t width;
	uint16_t height;
	uint64_t generation;
	uint64_t sequence;
	bool full;
};

int video_init(const char *video_device, const char *jpeg_mode_path,
	const char *jpeg_quality_path, unsigned jpeg_quality);
void video_shutdown(void);
void video_set_power_state(bool power_on);
bool video_is_online(void);
void video_get_dimensions(uint16_t *width, uint16_t *height);
void video_free_frame(struct capture_frame *frame);
int video_capture_for_client(struct capture_frame *frame, uint64_t after_sequence, bool require_full);
int video_capture_fresh(struct capture_frame *frame);

#endif
