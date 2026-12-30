#pragma once

#include "ds3_state.h"

void ds3_input_init(void);
void ds3_input_update(void);
void ds3_input_get_state(ds3_input_state_t *out);
ds3_wasd_mode_t ds3_input_get_wasd_mode(void);
bool ds3_input_is_help_open(void);
