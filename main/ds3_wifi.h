#pragma once

#include "ds3_state.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DS3_SETUP_AP_SSID "Cardputer-SixAxis-Setup"

void ds3_wifi_init(void);
void ds3_wifi_start_setup_ap(void);
void ds3_wifi_save_and_connect(const char *ssid, const char *pass);
void ds3_wifi_get_status(ds3_net_status_t *out);
size_t ds3_wifi_scan_json(char *buf, size_t buf_len);

#ifdef __cplusplus
}
#endif
