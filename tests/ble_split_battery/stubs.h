/* Minimal host-side API seam for src/ble_split_battery.c. */
#ifndef BLE_SPLIT_BATTERY_TEST_STUBS_H
#define BLE_SPLIT_BATTERY_TEST_STUBS_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#define CONFIG_ZMK_LOG_LEVEL 4
#define LOG_MODULE_DECLARE(...)
#define LOG_DBG(...)
#define LOG_ERR(...)
#define BUILD_ASSERT(condition, ...) _Static_assert(condition, #condition)

typedef int atomic_val_t;
typedef atomic_val_t atomic_t;
static inline atomic_val_t atomic_get(const atomic_t *target) { return *target; }
static inline atomic_val_t atomic_set(atomic_t *target, atomic_val_t value) {
    atomic_val_t prev = *target;
    *target = value;
    return prev;
}
static inline atomic_val_t atomic_inc(atomic_t *target) { return (*target)++; }

typedef int zmk_event_t;
#define ZMK_LISTENER(name, fn) static int (*const registered_listener)(const zmk_event_t *) = fn
#define ZMK_SUBSCRIPTION(listener, ev) static const char *const registered_subscription = #ev
#define ZMK_EV_EVENT_BUBBLE 0

struct k_work {
    void (*handler)(struct k_work *);
};
struct k_work_q {
    int unused;
};
#define K_WORK_DEFINE(name, fn) static struct k_work name = {.handler = fn}

struct k_work_q *zmk_workqueue_lowprio_work_q(void);
int k_work_submit_to_queue(struct k_work_q *queue, struct k_work *work);

struct zmk_split_battery_state {
    uint8_t level;
    bool charging;
};
bool zmk_split_battery_get_peer(struct zmk_split_battery_state *state);

/* Minimal Zephyr BLE UUID and GATT definitions. */
struct bt_uuid {
    uint8_t type;
};
struct bt_uuid_128 {
    struct bt_uuid uuid;
    uint8_t val[16];
};
#define BT_UUID_TYPE_128 2
#define BT_UUID_128_ENCODE(w32, w1, w2, w3, w48) \
    (uint8_t)((w48) >> 0), (uint8_t)((w48) >> 8), (uint8_t)((w48) >> 16), \
    (uint8_t)((w48) >> 24), (uint8_t)((w48) >> 32), (uint8_t)((w48) >> 40), \
    (uint8_t)((w3) >> 0), (uint8_t)((w3) >> 8), \
    (uint8_t)((w2) >> 0), (uint8_t)((w2) >> 8), \
    (uint8_t)((w1) >> 0), (uint8_t)((w1) >> 8), \
    (uint8_t)((w32) >> 0), (uint8_t)((w32) >> 8), (uint8_t)((w32) >> 16), (uint8_t)((w32) >> 24)
#define BT_UUID_INIT_128(value...) {.uuid = {.type = BT_UUID_TYPE_128}, .val = {value}}
#define BT_UUID_DECLARE_128(value...) ((const struct bt_uuid *)&((struct bt_uuid_128)BT_UUID_INIT_128(value)))

#define BT_GATT_CHRC_READ 0x02
#define BT_GATT_CHRC_NOTIFY 0x10
#define BT_GATT_PERM_READ_ENCRYPT 0x04
#define BT_GATT_PERM_WRITE_ENCRYPT 0x08
#define BT_GATT_CCC_NOTIFY 0x0001

struct bt_conn {
    int unused;
};
struct bt_gatt_attr;
typedef ssize_t (*bt_gatt_attr_read_func_t)(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                            void *buf, uint16_t len, uint16_t offset);
typedef void (*bt_gatt_ccc_cfg_changed_t)(const struct bt_gatt_attr *attr, uint16_t value);

struct bt_gatt_attr {
    const char *kind;
    const struct bt_uuid *uuid;
    uint8_t props;
    uint8_t perm;
    bt_gatt_attr_read_func_t read;
    bt_gatt_ccc_cfg_changed_t ccc_changed;
};

struct bt_gatt_service_static {
    const struct bt_gatt_attr *attrs;
    size_t attr_count;
};

#define BT_GATT_PRIMARY_SERVICE(_uuid) \
    {.kind = "service", .uuid = _uuid, .props = 0, .perm = 0, .read = NULL, .ccc_changed = NULL}

#define BT_GATT_CHARACTERISTIC(_uuid, _props, _perm, _read, _write, _user_data) \
    {.kind = "chrc_decl", .uuid = _uuid, .props = _props, .perm = 0, .read = NULL, .ccc_changed = NULL}, \
    {.kind = "chrc_val", .uuid = _uuid, .props = _props, .perm = _perm, .read = _read, .ccc_changed = NULL}

#define BT_GATT_CCC(_cfg_changed, _perm) \
    {.kind = "ccc", .uuid = NULL, .props = 0, .perm = _perm, .read = NULL, .ccc_changed = _cfg_changed}

#define BT_GATT_SERVICE_DEFINE(_name, ...) \
    static const struct bt_gatt_attr _name##_attrs[] = {__VA_ARGS__}; \
    static const struct bt_gatt_service_static _name = { \
        .attrs = _name##_attrs, \
        .attr_count = sizeof(_name##_attrs) / sizeof(_name##_attrs[0]), \
    }

ssize_t bt_gatt_attr_read(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                          uint16_t buf_len, uint16_t offset, const void *value,
                          uint16_t value_len);
int bt_gatt_notify(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *data,
                   uint16_t len);

#endif
