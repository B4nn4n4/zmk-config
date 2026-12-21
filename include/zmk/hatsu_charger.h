/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <zmk/event_manager.h>

struct hatsu_charge_changed {
    bool active;
};
ZMK_EVENT_DECLARE(hatsu_charge_changed);

enum hatsu_charge_display {
    HATSU_ON_BATTERY,
    HATSU_POWERED,
    HATSU_CHARGE_PULSE,
    HATSU_CHARGE_GREEN,
    HATSU_QI_PULSE,
};

enum hatsu_charge_display hatsu_charge_display_get(void);
uint8_t hatsu_charge_percent(void);
bool hatsu_charge_active(void);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
bool hatsu_charge_is_qi(void);
bool hatsu_qi_keep_awake(void);
#endif
#ifdef CONFIG_HATSU_QI_WAKE
void hatsu_qi_prepare_sleep(void);
void hatsu_qi_wake_report(uint8_t out[10]);
#ifdef CONFIG_HATSU_QI_WAKE_TEST
bool hatsu_qi_short_sleep(void);
#endif
#endif
