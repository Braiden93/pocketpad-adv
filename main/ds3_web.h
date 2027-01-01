#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void ds3_web_init(void);
int  ds3_web_client_count(void);
bool ds3_web_notify_status(void);

#ifdef __cplusplus
}
#endif
