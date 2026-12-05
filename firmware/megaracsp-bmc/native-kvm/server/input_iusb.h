#ifndef KVM_INPUT_IUSB_H
#define KVM_INPUT_IUSB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

int input_init_direct(const char *usb_device);
int input_adopt_file(const char *path, const char *usb_device);
int input_adopt_adviserd(pid_t pid, const char *usb_device);
void input_shutdown(void);
bool input_is_enabled(void);

int input_send_keyboard(const uint8_t report[8]);
int input_send_keyboard_retry(const uint8_t report[8]);
int input_send_mouse(uint8_t buttons, uint16_t x, uint16_t y, int8_t wheel);
void input_release_all(void);
void input_paste_text(const uint8_t *text, size_t length, const uint8_t restore_keyboard[8]);
int input_handle_mouse_form(const char *body);

#endif
