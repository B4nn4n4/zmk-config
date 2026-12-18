/* SPDX-License-Identifier: MIT */
#pragma once

#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/sys/util.h>

/* Preincluded only for ZMK's activity.c. Its catch-all callback otherwise
 * counts every private heartbeat as user input, even on the sending half.
 * The peripheral has no proxy device instance.
 */
#if IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
#define BATTERY_INPUT_DEVICE DEVICE_DT_GET(DT_NODELABEL(split_battery_proxy))
#else
#define BATTERY_INPUT_DEVICE DEVICE_DT_GET(DT_NODELABEL(split_battery_source))
#endif

#undef INPUT_CALLBACK_DEFINE
#define INPUT_CALLBACK_DEFINE(device_filter, fn, data)                                             \
    static void fn##_filtered(struct input_event *event, void *user_data) {                        \
        if (event->dev != BATTERY_INPUT_DEVICE) {                                                  \
            fn(event, user_data);                                                                  \
        }                                                                                          \
    }                                                                                              \
    INPUT_CALLBACK_DEFINE_NAMED(device_filter, fn##_filtered, data, fn)
