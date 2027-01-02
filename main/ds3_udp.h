#pragma once

#include <stdbool.h>

#define DS3_UDP_PORT 5050

#ifdef __cplusplus
extern "C" {
#endif

void ds3_udp_init(void);
bool ds3_udp_notify_status(void);
int  ds3_udp_client_count(void);

#ifdef __cplusplus
}
#endif
