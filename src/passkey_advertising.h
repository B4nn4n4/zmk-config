/* SPDX-License-Identifier: MIT */
#pragma once

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/uuid.h>

/* Preincluded only in ZMK's ble.c. Keep the existing advertising lifecycle,
 * flags, appearance and name. The three UUIDs fit in the Hatsu's legacy AD. */
static inline const struct bt_data *passkey_advertising(struct bt_data *ad, size_t count) {
    static const uint8_t services[] = {
        BT_UUID_16_ENCODE(BT_UUID_HIDS_VAL),
        BT_UUID_16_ENCODE(BT_UUID_BAS_VAL),
        BT_UUID_16_ENCODE(0xfffd),
    };
    for (size_t i = 0; i < count; i++) {
        if (ad[i].type == BT_DATA_UUID16_SOME) {
            ad[i].data = services;
            ad[i].data_len = sizeof(services);
            break;
        }
    }
    return ad;
}

#define bt_le_adv_start(params, ad, n, sd, m) \
    bt_le_adv_start(params, passkey_advertising(ad, n), n, sd, m)
