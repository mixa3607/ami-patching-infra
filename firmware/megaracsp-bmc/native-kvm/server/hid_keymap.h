#ifndef KVM_HID_KEYMAP_H
#define KVM_HID_KEYMAP_H

#include <stdint.h>

uint8_t hid_keysym_to_usage(uint32_t keysym, uint8_t *modifier);
uint8_t hid_ascii_to_usage(uint8_t character, uint8_t *modifier);

#endif
