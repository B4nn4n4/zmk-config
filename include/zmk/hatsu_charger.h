/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <zmk/event_manager.h>

struct hatsu_charge_changed {
    bool active;
};
ZMK_EVENT_DECLARE(hatsu_charge_changed);

bool hatsu_charge_active(void);
