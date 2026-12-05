#define _GNU_SOURCE
#include "video.h"
#include "util.h"
#include "../ami_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define VIDEO_MAX_WIDTH 1920U
#define VIDEO_MAX_HEIGHT 1200U
#define FRAME_CACHE_MAX_BYTES (8U * 1024U * 1024U)
#define FRAME_CACHE_MAX_COUNT 64U

struct cached_frame {
	struct capture_frame frame;
	struct cached_frame *next;
};

static struct {
	int fd;
	uint8_t *map;
	uint16_t width;
	uint16_t height;
	bool online;
	bool force_pending;
	bool power_known;
	bool power_on;
	uint64_t generation;
	time_t last_restart;
	uint64_t frame_sequence;
	struct cached_frame *cache_head;
	struct cached_frame *cache_tail;
	size_t cache_bytes;
	unsigned cache_count;
	const char *jpeg_quality_path;
	unsigned jpeg_quality;
	pthread_mutex_t lock;
} video = {
	.fd = -1,
	.map = MAP_FAILED,
	.width = 1024,
	.height = 768,
	.lock = PTHREAD_MUTEX_INITIALIZER,
};

static int video_command(int32_t opcode, struct astcap_ioctl *request)
{
	memset(request, 0, sizeof(*request));
	request->opcode = opcode;
	if (ioctl(video.fd, ASTCAP_IOCCMD, request) < 0)
		return -1;
	if (request->error != (int32_t)ASTCAP_IOCTL_SUCCESS) {
		errno = request->error == (int32_t)ASTCAP_IOCTL_BLANK_SCREEN ? ENODATA : EAGAIN;
		return -1;
	}
	return 0;
}

static int start_capture_locked(void)
{
	struct astcap_ioctl request;
	if (video_command(ASTCAP_IOCTL_START_CAPTURE, &request) < 0)
		return -1;
	video.generation++;
	video.force_pending = true;
	video.last_restart = time(NULL);
	if (video.jpeg_quality_path != NULL &&
	    kvm_write_unsigned_setting(video.jpeg_quality_path, video.jpeg_quality) < 0)
		kvm_log("warning: cannot set JPEG table selector through %s: %s",
			video.jpeg_quality_path, strerror(errno));
	return 0;
}

void video_free_frame(struct capture_frame *frame)
{
	free(frame->jpeg);
	memset(frame, 0, sizeof(*frame));
}

static int capture_jpeg_locked(struct capture_frame *frame, bool force_full)
{
	struct astcap_tile_info tile = {0};
	struct astcap_video_header video_header;
	struct astcap_ioctl request;
	const uint8_t *jpeg;
	size_t size;
	unsigned block_size;
	unsigned x;
	unsigned y;
	int append_eoi = 0;
	uint8_t *copy = NULL;
	bool expected_full;
	int result = -1;

	memset(frame, 0, sizeof(*frame));
	if (video.power_known && !video.power_on) {
		errno = ENODATA;
		return -1;
	}
	if (force_full && !video.force_pending && start_capture_locked() < 0)
		goto out;
	if (!force_full && !video.online && time(NULL) != video.last_restart &&
	    start_capture_locked() < 0)
		goto out;
	expected_full = video.force_pending;
	memset(&request, 0, sizeof(request));
	request.opcode = ASTCAP_IOCTL_GET_VIDEO;
	request.ptr = &tile;
	if (ioctl(video.fd, ASTCAP_IOCCMD, &request) < 0)
		goto out;
	if (request.error != (int32_t)ASTCAP_IOCTL_SUCCESS) {
		if (request.error == (int32_t)ASTCAP_IOCTL_BLANK_SCREEN)
			errno = ENODATA;
		else if (request.error == (int32_t)ASTCAP_IOCTL_NO_VIDEO_CHANGE)
			errno = EALREADY;
		else
			errno = EAGAIN;
		video.online = request.error == (int32_t)ASTCAP_IOCTL_NO_VIDEO_CHANGE;
		goto out;
	}
	memcpy(&video_header, video.map, sizeof(video_header));
	size = request.size;
	jpeg = video.map + ASTCAP_HEADER_SIZE;
	if (size < 4 || size > ASTCAP_COMPRESS_SIZE || tile.compressed_size != size ||
	    jpeg[0] != 0xff || jpeg[1] != 0xd8 || video_header.source_x == 0 ||
	    video_header.source_y == 0 || video_header.source_x > VIDEO_MAX_WIDTH ||
	    video_header.source_y > VIDEO_MAX_HEIGHT || tile.width == 0 || tile.height == 0 ||
	    tile.width > UINT16_MAX || tile.height > UINT16_MAX) {
		errno = EPROTO;
		goto out;
	}
	block_size = video_header.mode_420 ? 16U : 8U;
	x = (unsigned)tile.pos_x * block_size;
	y = (unsigned)tile.pos_y * block_size;
	if (x >= video_header.source_x || y >= video_header.source_y ||
	    tile.width > video_header.source_x - x || tile.height > video_header.source_y - y) {
		errno = EPROTO;
		goto out;
	}
	if (jpeg[size - 2] != 0xff || jpeg[size - 1] != 0xd9) {
		size_t i;
		for (i = size; i >= 2; --i) {
			if (jpeg[i - 2] == 0xff && jpeg[i - 1] == 0xd9) {
				size = i;
				break;
			}
		}
		if (i < 2)
			append_eoi = 1;
	}
	copy = malloc(size + (append_eoi ? 2 : 0));
	if (copy == NULL)
		goto out;
	memcpy(copy, jpeg, size);
	if (append_eoi) {
		copy[size++] = 0xff;
		copy[size++] = 0xd9;
	}
	frame->jpeg = copy;
	frame->jpeg_size = size;
	frame->framebuffer_width = video_header.source_x;
	frame->framebuffer_height = video_header.source_y;
	frame->x = (uint16_t)x;
	frame->y = (uint16_t)y;
	frame->width = (uint16_t)tile.width;
	frame->height = (uint16_t)tile.height;
	frame->generation = video.generation;
	frame->full = expected_full || (x == 0 && y == 0 &&
		tile.width == video_header.source_x && tile.height == video_header.source_y);
	video.width = video_header.source_x;
	video.height = video_header.source_y;
	video.online = true;
	video.force_pending = false;
	result = 0;
out:
	return result;
}

static int clone_capture_frame(struct capture_frame *destination, const struct capture_frame *source)
{
	*destination = *source;
	destination->jpeg = malloc(source->jpeg_size);
	if (destination->jpeg == NULL) {
		memset(destination, 0, sizeof(*destination));
		return -1;
	}
	memcpy(destination->jpeg, source->jpeg, source->jpeg_size);
	return 0;
}

static void evict_cached_frame_locked(void)
{
	struct cached_frame *cached = video.cache_head;
	if (cached == NULL)
		return;
	video.cache_head = cached->next;
	if (video.cache_head == NULL)
		video.cache_tail = NULL;
	video.cache_bytes -= cached->frame.jpeg_size;
	video.cache_count--;
	video_free_frame(&cached->frame);
	free(cached);
}

static int cache_capture_frame_locked(struct capture_frame *frame)
{
	struct cached_frame *cached = calloc(1, sizeof(*cached));
	frame->sequence = ++video.frame_sequence;
	if (cached == NULL || clone_capture_frame(&cached->frame, frame) < 0) {
		free(cached);
		return -1;
	}
	if (video.cache_tail == NULL)
		video.cache_head = cached;
	else
		video.cache_tail->next = cached;
	video.cache_tail = cached;
	video.cache_bytes += frame->jpeg_size;
	video.cache_count++;
	while (video.cache_head != video.cache_tail &&
	       (video.cache_bytes > FRAME_CACHE_MAX_BYTES ||
	        video.cache_count > FRAME_CACHE_MAX_COUNT))
		evict_cached_frame_locked();
	return 0;
}

static struct cached_frame *find_cached_frame_locked(uint64_t after_sequence, bool require_full)
{
	struct cached_frame *cached;
	struct cached_frame *full = NULL;
	if (after_sequence == 0) {
		for (cached = video.cache_head; cached != NULL; cached = cached->next)
			if (cached->frame.full)
				full = cached;
		return full;
	}
	for (cached = video.cache_head; cached != NULL; cached = cached->next) {
		if (cached->frame.sequence == after_sequence + 1 && !require_full)
			return cached;
		if (cached->frame.sequence > after_sequence && cached->frame.full && full == NULL)
			full = cached;
	}
	return full;
}

int video_init(const char *video_device, const char *jpeg_mode_path,
	const char *jpeg_quality_path, unsigned jpeg_quality)
{
	if (kvm_write_unsigned_setting(jpeg_mode_path, 2) < 0) {
		kvm_log("cannot enable JPEG mode through %s: %s", jpeg_mode_path, strerror(errno));
		return -1;
	}
	video.fd = open(video_device, O_RDONLY | O_SYNC | O_CLOEXEC);
	if (video.fd < 0) {
		kvm_log("cannot open %s: %s", video_device, strerror(errno));
		return -1;
	}
	video.map = mmap(NULL, ASTCAP_MAP_SIZE, PROT_READ, MAP_SHARED, video.fd, 0);
	if (video.map == MAP_FAILED) {
		kvm_log("cannot mmap %s: %s", video_device, strerror(errno));
		return -1;
	}
	video.jpeg_quality_path = jpeg_quality_path;
	video.jpeg_quality = jpeg_quality;
	pthread_mutex_lock(&video.lock);
	if ((!video.power_known || video.power_on) && start_capture_locked() < 0) {
		pthread_mutex_unlock(&video.lock);
		kvm_log("cannot start persistent video capture: %s", strerror(errno));
		return -1;
	}
	pthread_mutex_unlock(&video.lock);
	return 0;
}

void video_shutdown(void)
{
	struct astcap_ioctl request;
	while (video.cache_head != NULL)
		evict_cached_frame_locked();
	if (video.fd >= 0) {
		memset(&request, 0, sizeof(request));
		request.opcode = ASTCAP_IOCTL_STOP_CAPTURE;
		if (ioctl(video.fd, ASTCAP_IOCCMD, &request) < 0)
			kvm_log("warning: STOP_CAPTURE failed: %s", strerror(errno));
	}
	if (video.map != MAP_FAILED) {
		munmap(video.map, ASTCAP_MAP_SIZE);
		video.map = MAP_FAILED;
	}
	if (video.fd >= 0) {
		close(video.fd);
		video.fd = -1;
	}
}

void video_set_power_state(bool power_on)
{
	pthread_mutex_lock(&video.lock);
	if (!video.power_known || video.power_on != power_on) {
		video.online = false;
		video.force_pending = false;
		video.last_restart = 0;
	}
	video.power_known = true;
	video.power_on = power_on;
	pthread_mutex_unlock(&video.lock);
}

bool video_is_online(void)
{
	bool online;
	pthread_mutex_lock(&video.lock);
	online = video.online;
	pthread_mutex_unlock(&video.lock);
	return online;
}

void video_get_dimensions(uint16_t *width, uint16_t *height)
{
	pthread_mutex_lock(&video.lock);
	*width = video.width != 0 ? video.width : 1024;
	*height = video.height != 0 ? video.height : 768;
	pthread_mutex_unlock(&video.lock);
}

int video_capture_for_client(struct capture_frame *frame, uint64_t after_sequence, bool require_full)
{
	struct cached_frame *cached;
	bool force_capture = require_full || after_sequence == 0;
	int result;
	pthread_mutex_lock(&video.lock);
	cached = find_cached_frame_locked(after_sequence, require_full);
	if (cached != NULL) {
		result = clone_capture_frame(frame, &cached->frame);
		pthread_mutex_unlock(&video.lock);
		return result;
	}
	if (video.cache_tail != NULL && video.cache_tail->frame.sequence > after_sequence)
		force_capture = true;
	result = capture_jpeg_locked(frame, force_capture);
	if (result == 0 && cache_capture_frame_locked(frame) < 0) {
		kvm_log("warning: cannot cache captured frame");
		video.online = false;
	}
	pthread_mutex_unlock(&video.lock);
	return result;
}

int video_capture_fresh(struct capture_frame *frame)
{
	int result;
	pthread_mutex_lock(&video.lock);
	result = capture_jpeg_locked(frame, true);
	if (result == 0 && cache_capture_frame_locked(frame) < 0) {
		kvm_log("warning: cannot cache captured frame");
		video.online = false;
	}
	pthread_mutex_unlock(&video.lock);
	return result;
}
