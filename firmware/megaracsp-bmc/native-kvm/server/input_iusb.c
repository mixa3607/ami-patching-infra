#define _GNU_SOURCE
#include "input_iusb.h"
#include "hid_keymap.h"
#include "http_parse.h"
#include "util.h"
#include "../ami_abi.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define IUSB_BUFFER_SIZE 16384
#define QUEUE_FULL_WARNING 100
#define PASTE_KEY_HOLD_MS 15U
#define PASTE_KEY_RELEASE_MS 15U
#define PASTE_ENTER_EXTRA_MS 15U
#define ADVISERD_GLOBAL_BASE ((off_t)0x27588)
#define ADVISERD_MOUSE_ADDRESS (ADVISERD_GLOBAL_BASE + 24)
#define ADVISERD_KEYBOARD_ADDRESS (ADVISERD_GLOBAL_BASE + 36)
#define ADVISERD_TERM_WAIT_MS 5000
#define ADVISERD_KILL_WAIT_MS 5000
#define ADOPT_FILE_SIZE (2U * sizeof(struct iusb_request_release))

static struct {
	int fd;
	struct iusb_request_release keyboard;
	struct iusb_request_release mouse;
	bool keyboard_reserved;
	bool mouse_reserved;
	bool enabled;
	uint32_t sequence;
	uint16_t mouse_x;
	uint16_t mouse_y;
	pthread_mutex_t lock;
} input = {
	.fd = -1,
	.sequence = 1,
	.mouse_x = 16384,
	.mouse_y = 16384,
	.lock = PTHREAD_MUTEX_INITIALIZER,
};

static uint8_t iusb_checksum(const struct iusb_header *header)
{
	const uint8_t *bytes = (const uint8_t *)header;
	uint8_t sum = 0;
	size_t i;
	for (i = 0; i < sizeof(*header); ++i)
		sum = (uint8_t)(sum + bytes[i]);
	return (uint8_t)(0U - sum);
}

static void form_hid_header(struct iusb_header *header,
	const struct iusb_request_release *reservation, uint8_t protocol, uint32_t payload_length)
{
	memset(header, 0, sizeof(*header));
	memcpy(header->signature, "IUSB    ", 8);
	header->major = 1;
	header->header_len = sizeof(*header);
	header->data_packet_len = payload_length;
	header->device_type = reservation->device.device_type;
	header->protocol = protocol;
	header->direction = IUSB_FROM_REMOTE;
	header->device_no = reservation->device.device_no;
	header->interface_no = reservation->device.interface_no;
	header->instance = reservation->device.instance;
	header->sequence_no = input.sequence++;
	header->key = reservation->key;
	header->header_checksum = iusb_checksum(header);
}

static void sleep_ms(unsigned milliseconds)
{
	struct timespec remaining = {
		.tv_sec = (time_t)(milliseconds / 1000U),
		.tv_nsec = (long)((milliseconds % 1000U) * 1000000UL),
	};
	while (!kvm_stopping && nanosleep(&remaining, &remaining) < 0 && errno == EINTR)
		;
}

static int send_keyboard_locked(const uint8_t report[8])
{
	uint8_t packet[sizeof(struct iusb_hid_packet) + 8];
	struct iusb_hid_packet *hid = (struct iusb_hid_packet *)packet;
	int result;
	memset(packet, 0, sizeof(packet));
	form_hid_header(&hid->header, &input.keyboard, IUSB_PROTOCOL_KEYBOARD_DATA, 9);
	hid->data_length = 8;
	memcpy(hid->data, report, 8);
	result = ioctl(input.fd, USB_KEYBD_DATA, packet);
	if (result == QUEUE_FULL_WARNING || result > 0) {
		errno = EBUSY;
		return -1;
	}
	return result < 0 ? -1 : 0;
}

static int send_keyboard_retry_locked(const uint8_t report[8])
{
	unsigned attempt;
	for (attempt = 0; attempt < 25; ++attempt) {
		if (send_keyboard_locked(report) == 0)
			return 0;
		if (errno != EBUSY && errno != EINTR)
			return -1;
		sleep_ms(4);
	}
	errno = EBUSY;
	return -1;
}

static int send_mouse_locked(uint8_t buttons, uint16_t x, uint16_t y, int8_t wheel)
{
	uint8_t packet[sizeof(struct iusb_hid_packet) + sizeof(struct iusb_absolute_mouse_report)];
	struct iusb_hid_packet *hid = (struct iusb_hid_packet *)packet;
	struct iusb_absolute_mouse_report report;
	int result;
	memset(packet, 0, sizeof(packet));
	form_hid_header(&hid->header, &input.mouse, IUSB_PROTOCOL_MOUSE_DATA, 7);
	hid->data_length = sizeof(report);
	report.buttons = buttons & 7;
	report.x = x;
	report.y = y;
	report.wheel = wheel;
	memcpy(hid->data, &report, sizeof(report));
	result = ioctl(input.fd, USB_MOUSE_DATA, packet);
	if (result == QUEUE_FULL_WARNING) {
		errno = EBUSY;
		return -1;
	}
	if (result >= 0) {
		input.mouse_x = x;
		input.mouse_y = y;
	}
	return result < 0 ? -1 : 0;
}

static int reserve_interface(uint8_t type, struct iusb_request_release *reservation)
{
	uint8_t *buffer = calloc(1, IUSB_BUFFER_SIZE);
	struct iusb_free_device_info *free_info;
	int result = -1;
	if (buffer == NULL)
		return -1;
	free_info = (struct iusb_free_device_info *)buffer;
	free_info->device_type = type;
	free_info->lock_type = IUSB_LOCK_EXCLUSIVE;
	if (ioctl(input.fd, USB_GET_INTERFACES, buffer) < 0 || free_info->list.count == 0) {
		errno = EBUSY;
		goto out;
	}
	memset(reservation, 0, sizeof(*reservation));
	memcpy(&reservation->device, &free_info->list.devices[0], sizeof(reservation->device));
	if (ioctl(input.fd, USB_REQ_INTERFACE, reservation) < 0)
		goto out;
	result = 0;
out:
	free(buffer);
	return result;
}

static int read_process_identity(pid_t pid, unsigned long long *start_time, char *process_state)
{
	char path[64];
	char buffer[1024];
	char *position;
	char *token;
	char *saveptr = NULL;
	ssize_t length;
	int fd;
	unsigned field = 3;

	snprintf(path, sizeof(path), "/proc/%ld/stat", (long)pid);
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	length = read(fd, buffer, sizeof(buffer) - 1);
	close(fd);
	if (length <= 0) {
		errno = ESRCH;
		return -1;
	}
	buffer[length] = '\0';
	position = strrchr(buffer, ')');
	if (position == NULL || position[1] != ' ') {
		errno = EPROTO;
		return -1;
	}
	token = strtok_r(position + 2, " ", &saveptr);
	while (token != NULL) {
		if (field == 3 && process_state != NULL)
			*process_state = token[0];
		if (field == 22) {
			char *end;
			errno = 0;
			*start_time = strtoull(token, &end, 10);
			if (errno != 0 || *end != '\0') {
				errno = EPROTO;
				return -1;
			}
			return 0;
		}
		field++;
		token = strtok_r(NULL, " ", &saveptr);
	}
	errno = EPROTO;
	return -1;
}

static int verify_adviserd_executable(pid_t pid)
{
	char path[64];
	char executable[512];
	const char *name;
	ssize_t length;
	snprintf(path, sizeof(path), "/proc/%ld/exe", (long)pid);
	length = readlink(path, executable, sizeof(executable) - 1);
	if (length < 0)
		return -1;
	executable[length] = '\0';
	name = strrchr(executable, '/');
	name = name == NULL ? executable : name + 1;
	if (strcmp(name, "adviserd") != 0) {
		kvm_log("PID %ld executable is %s, not adviserd", (long)pid, executable);
		errno = EINVAL;
		return -1;
	}
	return 0;
}

static int process_is_original(pid_t pid, unsigned long long expected_start_time)
{
	unsigned long long current_start_time;
	char process_state = '\0';
	if (read_process_identity(pid, &current_start_time, &process_state) < 0)
		return 0;
	return current_start_time == expected_start_time && process_state != 'Z';
}

static int wait_for_process_exit(pid_t pid, unsigned long long start_time, unsigned timeout_ms)
{
	struct timespec pause = {.tv_sec = 0, .tv_nsec = 100000000L};
	unsigned waited = 0;
	while (waited < timeout_ms) {
		if (!process_is_original(pid, start_time))
			return 0;
		nanosleep(&pause, NULL);
		waited += 100;
	}
	errno = ETIMEDOUT;
	return -1;
}

static int stop_adviserd(pid_t pid, unsigned long long start_time)
{
	if (!process_is_original(pid, start_time)) {
		errno = ESRCH;
		return -1;
	}
	kvm_log("sending SIGTERM to adviserd PID %ld", (long)pid);
	if (kill(pid, SIGTERM) < 0)
		return -1;
	if (wait_for_process_exit(pid, start_time, ADVISERD_TERM_WAIT_MS) == 0)
		return 0;
	if (!process_is_original(pid, start_time))
		return 0;
	kvm_log("adviserd PID %ld did not exit after %u ms; sending SIGKILL",
		(long)pid, ADVISERD_TERM_WAIT_MS);
	if (kill(pid, SIGKILL) < 0)
		return -1;
	return wait_for_process_exit(pid, start_time, ADVISERD_KILL_WAIT_MS);
}

static int read_exact_at(int fd, void *buffer, size_t length, off_t offset)
{
	uint8_t *bytes = buffer;
	while (length != 0) {
		ssize_t count = pread(fd, bytes, length, offset);
		if (count < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (count == 0) {
			errno = EIO;
			return -1;
		}
		bytes += count;
		offset += count;
		length -= (size_t)count;
	}
	return 0;
}

static int validate_adopted_interface(const struct iusb_request_release *record,
	uint8_t expected_type, const char *name)
{
	const struct iusb_device_info *device = &record->device;
	if (device->device_type != expected_type || device->lock_type != IUSB_LOCK_EXCLUSIVE ||
	    device->device_no > 15 || device->interface_no > 7 || device->instance > 7 ||
	    record->key == 0) {
		kvm_log("invalid adopted %s record: type=0x%02x dev=%u if=%u lock=%u instance=%u key=0x%08lx",
			name, device->device_type, device->device_no, device->interface_no,
			device->lock_type, device->instance, (unsigned long)record->key);
		errno = EPROTO;
		return -1;
	}
	return 0;
}

static int validate_adopted_pair(const struct iusb_request_release *mouse,
	const struct iusb_request_release *keyboard)
{
	if (validate_adopted_interface(mouse, IUSB_DEVICE_MOUSE, "mouse") < 0 ||
	    validate_adopted_interface(keyboard, IUSB_DEVICE_KEYBOARD, "keyboard") < 0)
		return -1;
	if (mouse->device.device_no != keyboard->device.device_no ||
	    mouse->device.interface_no == keyboard->device.interface_no) {
		kvm_log("adopted keyboard and mouse device/interface pairing is inconsistent");
		errno = EPROTO;
		return -1;
	}
	return 0;
}

static void install_adopted_records(const struct iusb_request_release *mouse,
	const struct iusb_request_release *keyboard)
{
	input.mouse = *mouse;
	input.keyboard = *keyboard;
	input.mouse_reserved = true;
	input.keyboard_reserved = true;
	kvm_log("adopted HID keys: keyboard dev=%u if=%u key=0x%08lx; mouse dev=%u if=%u key=0x%08lx",
		input.keyboard.device.device_no, input.keyboard.device.interface_no,
		(unsigned long)input.keyboard.key, input.mouse.device.device_no,
		input.mouse.device.interface_no, (unsigned long)input.mouse.key);
}

static int configure_absolute_mouse(void)
{
	struct iusb_ioctl_data mode;
	memset(&mode, 0, sizeof(mode));
	mode.device = input.mouse.device;
	mode.key = input.mouse.key;
	return ioctl(input.fd, MOUSE_REL_TO_ABS, &mode);
}

static int enable_usb_upstream(void)
{
	return ioctl(input.fd, USB_ENABLE_ALL_DEVICE, NULL);
}

int input_adopt_file(const char *path, const char *usb_device)
{
	struct iusb_request_release records[2];
	struct stat metadata;
	int fd;

	fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (fstat(fd, &metadata) < 0)
		goto fail;
	if (!S_ISREG(metadata.st_mode) || metadata.st_size != (off_t)ADOPT_FILE_SIZE ||
	    (metadata.st_mode & 0777) != 0600 || metadata.st_uid != geteuid()) {
		kvm_log("adoption file must be an owned, mode-600 regular file of exactly %u bytes",
			(unsigned)ADOPT_FILE_SIZE);
		errno = EPERM;
		goto fail;
	}
	if (read_exact_at(fd, &records[0], sizeof(records[0]), 0) < 0 ||
	    read_exact_at(fd, &records[1], sizeof(records[1]), sizeof(records[0])) < 0)
		goto fail;
	close(fd);
	if (validate_adopted_pair(&records[0], &records[1]) < 0)
		return -1;
	input.fd = open(usb_device, O_RDWR | O_CLOEXEC);
	if (input.fd < 0)
		return -1;
	install_adopted_records(&records[0], &records[1]);
	if (enable_usb_upstream() < 0 || configure_absolute_mouse() < 0)
		return -1;
	input.enabled = true;
	return 0;
fail:
	close(fd);
	return -1;
}

int input_adopt_adviserd(pid_t pid, const char *usb_device)
{
	struct iusb_request_release mouse;
	struct iusb_request_release keyboard;
	char path[64];
	unsigned long long start_time;
	unsigned long long current_start_time;
	int memory_fd = -1;
	int result = -1;

	if (verify_adviserd_executable(pid) < 0 ||
	    read_process_identity(pid, &start_time, NULL) < 0)
		return -1;
	snprintf(path, sizeof(path), "/proc/%ld/mem", (long)pid);
	memory_fd = open(path, O_RDONLY | O_CLOEXEC);
	if (memory_fd < 0)
		return -1;
	if (read_exact_at(memory_fd, &mouse, sizeof(mouse), ADVISERD_MOUSE_ADDRESS) < 0 ||
	    read_exact_at(memory_fd, &keyboard, sizeof(keyboard), ADVISERD_KEYBOARD_ADDRESS) < 0)
		goto out;
	if (validate_adopted_pair(&mouse, &keyboard) < 0)
		goto out;
	input.fd = open(usb_device, O_RDWR | O_CLOEXEC);
	if (input.fd < 0)
		goto out;
	if (verify_adviserd_executable(pid) < 0 ||
	    read_process_identity(pid, &current_start_time, NULL) < 0 ||
	    current_start_time != start_time) {
		errno = ESRCH;
		goto out;
	}
	if (stop_adviserd(pid, start_time) < 0)
		goto out;
	install_adopted_records(&mouse, &keyboard);
	if (enable_usb_upstream() < 0 || configure_absolute_mouse() < 0)
		goto out;
	input.enabled = true;
	result = 0;
out:
	if (memory_fd >= 0)
		close(memory_fd);
	if (result < 0 && input.fd >= 0 && !input.mouse_reserved && !input.keyboard_reserved) {
		close(input.fd);
		input.fd = -1;
	}
	return result;
}

int input_init_direct(const char *usb_device)
{
	input.fd = open(usb_device, O_RDWR | O_CLOEXEC);
	if (input.fd < 0)
		return -1;
	if (enable_usb_upstream() < 0)
		return -1;
	if (reserve_interface(IUSB_DEVICE_KEYBOARD, &input.keyboard) < 0)
		return -1;
	input.keyboard_reserved = true;
	if (reserve_interface(IUSB_DEVICE_MOUSE, &input.mouse) < 0)
		return -1;
	input.mouse_reserved = true;
	if (configure_absolute_mouse() < 0)
		return -1;
	input.enabled = true;
	kvm_log("iUSB keyboard dev=%u if=%u key=0x%08lx; mouse dev=%u if=%u key=0x%08lx",
		input.keyboard.device.device_no, input.keyboard.device.interface_no,
		(unsigned long)input.keyboard.key, input.mouse.device.device_no,
		input.mouse.device.interface_no, (unsigned long)input.mouse.key);
	return 0;
}

void input_shutdown(void)
{
	if (input.enabled && input.fd >= 0) {
		uint8_t released[8] = {0};
		pthread_mutex_lock(&input.lock);
		if (input.keyboard_reserved)
			send_keyboard_locked(released);
		if (input.mouse_reserved)
			send_mouse_locked(0, input.mouse_x, input.mouse_y, 0);
		pthread_mutex_unlock(&input.lock);
	}
	if (input.mouse_reserved && input.fd >= 0) {
		if (ioctl(input.fd, USB_REL_INTERFACE, &input.mouse) < 0)
			kvm_log("warning: failed to release mouse interface: %s", strerror(errno));
		input.mouse_reserved = false;
	}
	if (input.keyboard_reserved && input.fd >= 0) {
		if (ioctl(input.fd, USB_REL_INTERFACE, &input.keyboard) < 0)
			kvm_log("warning: failed to release keyboard interface: %s", strerror(errno));
		input.keyboard_reserved = false;
	}
	if (input.fd >= 0) {
		close(input.fd);
		input.fd = -1;
	}
	input.enabled = false;
}

bool input_is_enabled(void)
{
	return input.enabled;
}

int input_send_keyboard(const uint8_t report[8])
{
	int rc;
	if (!input.enabled) {
		errno = ENODEV;
		return -1;
	}
	pthread_mutex_lock(&input.lock);
	rc = send_keyboard_locked(report);
	pthread_mutex_unlock(&input.lock);
	return rc;
}

int input_send_keyboard_retry(const uint8_t report[8])
{
	int rc;
	if (!input.enabled) {
		errno = ENODEV;
		return -1;
	}
	pthread_mutex_lock(&input.lock);
	rc = send_keyboard_retry_locked(report);
	pthread_mutex_unlock(&input.lock);
	return rc;
}

int input_send_mouse(uint8_t buttons, uint16_t x, uint16_t y, int8_t wheel)
{
	int rc;
	if (!input.enabled) {
		errno = ENODEV;
		return -1;
	}
	pthread_mutex_lock(&input.lock);
	rc = send_mouse_locked(buttons, x, y, wheel);
	pthread_mutex_unlock(&input.lock);
	return rc;
}

void input_release_all(void)
{
	uint8_t released[8] = {0};
	if (!input.enabled)
		return;
	pthread_mutex_lock(&input.lock);
	send_keyboard_locked(released);
	send_mouse_locked(0, input.mouse_x, input.mouse_y, 0);
	pthread_mutex_unlock(&input.lock);
}

void input_paste_text(const uint8_t *text, size_t length, const uint8_t restore_keyboard[8])
{
	uint8_t released[8] = {0};
	uint8_t report[8] = {0};
	size_t i;
	if (!input.enabled)
		return;
	pthread_mutex_lock(&input.lock);
	if (send_keyboard_retry_locked(released) < 0) {
		kvm_log("paste aborted before start: %s", strerror(errno));
		pthread_mutex_unlock(&input.lock);
		return;
	}
	sleep_ms(PASTE_KEY_RELEASE_MS);
	for (i = 0; i < length && !kvm_stopping; ++i) {
		uint8_t modifier;
		uint8_t usage;
		if (text[i] == '\r' && i + 1 < length && text[i + 1] == '\n')
			i++;
		usage = hid_ascii_to_usage(text[i] < 128 ? text[i] : '?', &modifier);
		if (usage == 0)
			continue;
		memset(report, 0, sizeof(report));
		report[0] = modifier;
		report[2] = usage;
		if (send_keyboard_retry_locked(report) < 0) {
			kvm_log("paste aborted at byte %zu/%zu on key-down: %s", i, length, strerror(errno));
			break;
		}
		sleep_ms(PASTE_KEY_HOLD_MS);
		if (send_keyboard_retry_locked(released) < 0) {
			kvm_log("paste aborted at byte %zu/%zu on key-up: %s", i, length, strerror(errno));
			break;
		}
		sleep_ms(usage == 0x28 ? PASTE_KEY_RELEASE_MS + PASTE_ENTER_EXTRA_MS : PASTE_KEY_RELEASE_MS);
	}
	send_keyboard_retry_locked(restore_keyboard);
	pthread_mutex_unlock(&input.lock);
}

int input_handle_mouse_form(const char *body)
{
	long x, y, width, height, buttons, wheel;
	uint16_t scaled_x;
	uint16_t scaled_y;
	if (http_parse_number(body, "x", &x) < 0 || http_parse_number(body, "y", &y) < 0 ||
	    http_parse_number(body, "width", &width) < 0 || http_parse_number(body, "height", &height) < 0 ||
	    http_parse_number(body, "buttons", &buttons) < 0 || http_parse_number(body, "wheel", &wheel) < 0 ||
	    width < 1 || height < 1 || buttons < 0 || buttons > 7 || wheel < -127 || wheel > 127)
		return -1;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x >= width) x = width - 1;
	if (y >= height) y = height - 1;
	scaled_x = width == 1 ? 0 : (uint16_t)((x * 32767L) / (width - 1));
	scaled_y = height == 1 ? 0 : (uint16_t)((y * 32767L) / (height - 1));
	return input_send_mouse((uint8_t)buttons, scaled_x, scaled_y, (int8_t)wheel);
}
