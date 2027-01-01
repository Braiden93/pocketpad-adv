#pragma once

#include "ds3_state.h"

#ifdef __cplusplus
extern "C" {
#endif

void ds3_usb_init(void);
ds3_usb_mode_t ds3_usb_get_mode(void);
void ds3_usb_switch_mode_and_reboot(ds3_usb_mode_t new_mode);
void ds3_usb_set_local_input(const ds3_input_state_t *state);
void ds3_usb_set_web_input(const ds3_input_state_t *state);
void ds3_usb_clear_web_input(void);
void ds3_usb_get_effective_input(ds3_input_state_t *out);
bool ds3_usb_is_web_active(void);
void ds3_usb_get_host_status(ds3_host_status_t *out);
void ds3_usb_set_battery(int pct, bool charging);
void ds3_usb_notify_host_change(void);
bool ds3_usb_is_connected(void);

#ifdef __cplusplus
}
#endif
