/*
 * Expose the split peripheral's cached battery telemetry over a dedicated
 * encrypted BLE GATT characteristic on the central half.
 *
 * Payload format (4 bytes): [version(1), available(0|1), level(0..100), charge_flags(0|1|3)].
 * When unavailable, disconnected, or stale, available is 0 and level/charge_flags are 0.
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

#include <zmk/event_manager.h>
#include <zmk/events/split_battery_state_changed.h>
#include <zmk/split_battery.h>
#include <zmk/workqueue.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define SPLIT_BATTERY_SERVICE_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x60f554b9, 0xec21, 0x443a, 0xb22f, 0x2eb6d9b88d27))
#define SPLIT_BATTERY_PEER_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xf22910da, 0x805a, 0x4335, 0x88bc, 0xe3053bb77382))

#define SPLIT_BATTERY_BLE_VERSION 1U

struct ble_split_battery_payload {
    uint8_t version;
    uint8_t available;
    uint8_t level;
    uint8_t charge_flags;
};
BUILD_ASSERT(sizeof(struct ble_split_battery_payload) == 4);

static atomic_t notify_enabled;
static atomic_t notify_gen;
static struct ble_split_battery_payload last_notified;
static atomic_val_t last_notified_gen;
static bool has_last_notified;

static struct ble_split_battery_payload build_snapshot(void) {
    struct zmk_split_battery_state state;
    struct ble_split_battery_payload payload = {
        .version = SPLIT_BATTERY_BLE_VERSION,
    };
    if (zmk_split_battery_get_peer(&state) && state.level <= 100U) {
        payload.available = 1U;
        payload.level = state.level;
        payload.charge_flags = state.charging ? (state.qi ? 3U : 1U) : 0U;
    }
    return payload;
}

static ssize_t read_peer_battery(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                                 uint16_t len, uint16_t offset) {
    struct ble_split_battery_payload payload = build_snapshot();
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &payload, sizeof(payload));
}

static void notify_peer_battery_work(struct k_work *work);
K_WORK_DEFINE(ble_split_battery_work, notify_peer_battery_work);

static void peer_battery_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value) {
    (void)attr;
    bool enabled = (value == BT_GATT_CCC_NOTIFY);
    atomic_set(&notify_enabled, enabled ? 1 : 0);
    if (enabled) {
        atomic_inc(&notify_gen);
        k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &ble_split_battery_work);
    }
}

/* Sort after existing static services (including Hatsu's) to preserve handles. */
BT_GATT_SERVICE_DEFINE(zzzz_split_battery, BT_GATT_PRIMARY_SERVICE(SPLIT_BATTERY_SERVICE_UUID),
                       BT_GATT_CHARACTERISTIC(SPLIT_BATTERY_PEER_UUID,
                                              BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
                                              BT_GATT_PERM_READ_ENCRYPT, read_peer_battery, NULL,
                                              NULL),
                       BT_GATT_CCC(peer_battery_ccc_changed,
                                   BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT));

static void notify_peer_battery_work(struct k_work *work) {
    (void)work;
    if (!atomic_get(&notify_enabled)) {
        has_last_notified = false;
        return;
    }

    atomic_val_t gen = atomic_get(&notify_gen);
    struct ble_split_battery_payload payload = build_snapshot();
    if (has_last_notified && gen == last_notified_gen &&
        memcmp(&payload, &last_notified, sizeof(payload)) == 0) {
        return;
    }

    int err = bt_gatt_notify(NULL, &zzzz_split_battery.attrs[1], &payload, sizeof(payload));
    if (err == 0) {
        last_notified = payload;
        last_notified_gen = gen;
        has_last_notified = true;
    } else {
        LOG_DBG("BLE split battery notify deferred: %d", err);
    }
}

static int ble_split_battery_listener(const zmk_event_t *eh) {
    (void)eh;
    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &ble_split_battery_work);
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(ble_split_battery, ble_split_battery_listener);
ZMK_SUBSCRIPTION(ble_split_battery, zmk_split_battery_state_changed);
