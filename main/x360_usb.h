#pragma once

#include "ds3_state.h"
#include "tinyusb.h"
#include "tusb.h"

#ifdef __cplusplus
extern "C" {
#endif

// Prepare XSM3 auth state, serial number, and crypto worker task
void x360_usb_prepare(void);

// Fill tinyusb_config_t with Xbox 360 wired (045E:028E) descriptors
void x360_usb_fill_config(tinyusb_config_t *cfg);

// Send 20-byte XInput report if endpoint 0x81 is ready
bool x360_usb_ready(void);
bool x360_usb_send_report(const ds3_input_state_t *in);

// Query LED ring (bits 0..3 = P1..P4), rumble, and XSM3 auth completion
uint8_t x360_usb_get_leds(void);
uint8_t x360_usb_get_rumble_small(void);
uint8_t x360_usb_get_rumble_large(void);
void    x360_usb_clear_rumble(void);
bool    x360_usb_is_authenticated(void);

#ifdef __cplusplus
}
#endif
