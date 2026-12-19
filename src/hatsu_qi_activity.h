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
