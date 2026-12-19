/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum hatsu_limit_policy { LIMIT_DEFAULT, LIMIT_ON, LIMIT_OFF };

bool hatsu_limit_enabled(void);
/* Only share a settled policy. A failed write preserves the last valid value. */
bool hatsu_limit_get_saved(enum hatsu_limit_policy *policy);
bool hatsu_limit_request(enum hatsu_limit_policy policy);
uint8_t hatsu_limit_status(void);
