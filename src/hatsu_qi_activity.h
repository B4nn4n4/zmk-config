/* SPDX-License-Identifier: MIT */
#pragma once

#include <zmk/hatsu_charger.h>
#include <zmk/usb.h>

/* Preincluded only in ZMK's activity.c on the automatic Qi central. Let
 * normal idle (including Studio locking) proceed. Only defer poweroff. */
static inline bool hatsu_activity_powered(void) {
    return zmk_usb_is_powered() || hatsu_qi_keep_awake();
}

#define zmk_usb_is_powered() hatsu_activity_powered()

#ifdef CONFIG_HATSU_QI_WAKE
#include <zephyr/sys/poweroff.h>
/* Only arm SENSE after device suspension succeeded. Leave the key matrix
 * wake configuration intact and keep this out of other poweroff paths. */
static inline void hatsu_activity_poweroff(void) {
    hatsu_qi_prepare_sleep();
    sys_poweroff();
}
#define sys_poweroff() hatsu_activity_poweroff()

#ifdef CONFIG_HATSU_QI_WAKE_TEST
enum { HATSU_NORMAL_SLEEP_MS = CONFIG_ZMK_IDLE_SLEEP_TIMEOUT };
#undef CONFIG_ZMK_IDLE_SLEEP_TIMEOUT
#define CONFIG_ZMK_IDLE_SLEEP_TIMEOUT (hatsu_qi_short_sleep() ? 30000 : HATSU_NORMAL_SLEEP_MS)
#endif
#endif
