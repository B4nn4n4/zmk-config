/* Host test harness for src/ble_split_battery.c. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stubs.h"
#include "../../src/ble_split_battery.c"

static struct k_work_q fake_lowprio_q;
static struct k_work *queued_work;
static int queue_submits;

static bool peer_available;
static struct zmk_split_battery_state peer_state;

static int notify_rc;
static int notify_calls;
static const struct bt_gatt_attr *last_notify_attr;
static uint8_t last_notify_data[16];
static uint16_t last_notify_len;

struct k_work_q *zmk_workqueue_lowprio_work_q(void) { return &fake_lowprio_q; }

int k_work_submit_to_queue(struct k_work_q *queue, struct k_work *work) {
    assert(queue == &fake_lowprio_q);
    queued_work = work;
    queue_submits++;
    return 1;
}

static void drain_work(void) {
    while (queued_work != NULL) {
        struct k_work *w = queued_work;
        queued_work = NULL;
        w->handler(w);
    }
}

bool zmk_split_battery_get_peer(struct zmk_split_battery_state *state) {
    if (!peer_available || state == NULL) {
        return false;
    }
    *state = peer_state;
    return true;
}

ssize_t bt_gatt_attr_read(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                          uint16_t buf_len, uint16_t offset, const void *value,
                          uint16_t value_len) {
    (void)conn;
    (void)attr;
    if (offset > value_len) {
        return -EINVAL;
    }
    uint16_t remain = value_len - offset;
    uint16_t copy_len = buf_len < remain ? buf_len : remain;
    if (copy_len > 0) {
        memcpy(buf, (const uint8_t *)value + offset, copy_len);
    }
    return copy_len;
}

int bt_gatt_notify(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *data,
                   uint16_t len) {
    assert(conn == NULL);
    notify_calls++;
    last_notify_attr = attr;
    last_notify_len = len;
    assert(len <= sizeof(last_notify_data));
    memcpy(last_notify_data, data, len);
    return notify_rc;
}

static void reset_state(void) {
    queued_work = NULL;
    queue_submits = 0;
    peer_available = false;
    peer_state = (struct zmk_split_battery_state){0};
    notify_rc = 0;
    notify_calls = 0;
    last_notify_attr = NULL;
    memset(last_notify_data, 0, sizeof(last_notify_data));
    last_notify_len = 0;
    atomic_set(&notify_enabled, 0);
    atomic_set(&notify_gen, 0);
    memset(&last_notified, 0, sizeof(last_notified));
    last_notified_gen = 0;
    has_last_notified = false;
}

static void assert_uuid_matches(const struct bt_uuid *uuid, const uint8_t expected[16]) {
    assert(uuid != NULL);
    assert(uuid->type == BT_UUID_TYPE_128);
    const struct bt_uuid_128 *u128 = (const struct bt_uuid_128 *)uuid;
    assert(memcmp(u128->val, expected, 16) == 0);
}

static void test_service_metadata(void) {
    reset_state();
    assert(zzzz_split_battery.attr_count == 4);
    assert(strcmp(registered_subscription, "zmk_split_battery_state_changed") == 0);

    const uint8_t expected_svc[16] = {
        BT_UUID_128_ENCODE(0x60f554b9, 0xec21, 0x443a, 0xb22f, 0x2eb6d9b88d27)
    };
    const uint8_t expected_chrc[16] = {
        BT_UUID_128_ENCODE(0xf22910da, 0x805a, 0x4335, 0x88bc, 0xe3053bb77382)
    };

    assert(strcmp(zzzz_split_battery.attrs[0].kind, "service") == 0);
    assert_uuid_matches(zzzz_split_battery.attrs[0].uuid, expected_svc);

    assert(strcmp(zzzz_split_battery.attrs[1].kind, "chrc_decl") == 0);
    assert(zzzz_split_battery.attrs[1].props == (BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY));

    assert(strcmp(zzzz_split_battery.attrs[2].kind, "chrc_val") == 0);
    assert_uuid_matches(zzzz_split_battery.attrs[2].uuid, expected_chrc);
    assert(zzzz_split_battery.attrs[2].perm == BT_GATT_PERM_READ_ENCRYPT);
    assert(zzzz_split_battery.attrs[2].read == read_peer_battery);

    assert(strcmp(zzzz_split_battery.attrs[3].kind, "ccc") == 0);
    assert(zzzz_split_battery.attrs[3].perm ==
           (BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT));
    assert(zzzz_split_battery.attrs[3].ccc_changed == peer_battery_ccc_changed);
}

static void test_read_snapshots(void) {
    reset_state();
    uint8_t buf[8];

    /* Unavailable peer must report available=0 and zeroed fields. */
    ssize_t n = read_peer_battery(NULL, &zzzz_split_battery.attrs[2], buf, sizeof(buf), 0);
    assert(n == 4);
    assert(buf[0] == 1 && buf[1] == 0 && buf[2] == 0 && buf[3] == 0);

    /* Genuine 0% discharging battery is distinct from unavailable. */
    peer_available = true;
    peer_state = (struct zmk_split_battery_state){.level = 0, .charging = false};
    n = read_peer_battery(NULL, &zzzz_split_battery.attrs[2], buf, sizeof(buf), 0);
    assert(n == 4);
    assert(buf[0] == 1 && buf[1] == 1 && buf[2] == 0 && buf[3] == 0);

    /* Charging at 74%. */
    peer_state = (struct zmk_split_battery_state){.level = 74, .charging = true};
    n = read_peer_battery(NULL, &zzzz_split_battery.attrs[2], buf, sizeof(buf), 0);
    assert(n == 4);
    assert(buf[0] == 1 && buf[1] == 1 && buf[2] == 74 && buf[3] == 1);

    /* Offset read returns tail bytes. */
    n = read_peer_battery(NULL, &zzzz_split_battery.attrs[2], buf, sizeof(buf), 2);
    assert(n == 2);
    assert(buf[0] == 74 && buf[1] == 1);

    peer_state.qi = true;
    assert(read_peer_battery(NULL, &zzzz_split_battery.attrs[2], buf, sizeof(buf), 0) == 4);
    assert(buf[3] == 3);
    peer_state.charging = false;
    assert(read_peer_battery(NULL, &zzzz_split_battery.attrs[2], buf, sizeof(buf), 0) == 4);
    assert(buf[3] == 0);

    /* Out-of-range level (> 100) is withheld as unavailable. */
    peer_state = (struct zmk_split_battery_state){.level = 101, .charging = true};
    n = read_peer_battery(NULL, &zzzz_split_battery.attrs[2], buf, sizeof(buf), 0);
    assert(n == 4);
    assert(buf[0] == 1 && buf[1] == 0 && buf[2] == 0 && buf[3] == 0);

    /* Disconnected/stale peer reverts to unavailable. */
    peer_available = false;
    n = read_peer_battery(NULL, &zzzz_split_battery.attrs[2], buf, sizeof(buf), 0);
    assert(n == 4);
    assert(buf[0] == 1 && buf[1] == 0 && buf[2] == 0 && buf[3] == 0);
}

static void test_source_notifications(void) {
    reset_state();
    peer_battery_ccc_changed(&zzzz_split_battery.attrs[3], BT_GATT_CCC_NOTIFY);
    const struct {
        bool available, charging, qi;
        uint8_t flags;
        int calls;
    } states[] = {
        {true, true, false, 1, 1},
        {true, true, true, 3, 2},
        {true, true, true, 3, 2}, /* Unchanged Qi heartbeat. */
        {true, true, false, 1, 3},
        {true, false, false, 0, 4},
        {false, false, false, 0, 5},
    };
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); i++) {
        peer_available = states[i].available;
        peer_state = (struct zmk_split_battery_state){
            .level = 60, .charging = states[i].charging, .qi = states[i].qi,
        };
        registered_listener(NULL);
        drain_work();
        const uint8_t expected[] = {1, peer_available, peer_available ? 60 : 0, states[i].flags};
        assert(notify_calls == states[i].calls && last_notify_len == sizeof(expected));
        assert(memcmp(last_notify_data, expected, sizeof(expected)) == 0);
    }
}

static void test_notifications_lifecycle(void) {
    reset_state();

    /* Event while CCC disabled does not call bt_gatt_notify. */
    peer_available = true;
    peer_state = (struct zmk_split_battery_state){.level = 60, .charging = false};
    assert(registered_listener(NULL) == ZMK_EV_EVENT_BUBBLE);
    assert(queue_submits == 1);
    drain_work();
    assert(notify_calls == 0);

    /* Enabling CCC queues work and pushes initial snapshot. */
    peer_battery_ccc_changed(&zzzz_split_battery.attrs[3], BT_GATT_CCC_NOTIFY);
    assert(queued_work == &ble_split_battery_work);
    drain_work();
    assert(notify_calls == 1);
    assert(last_notify_attr == &zzzz_split_battery.attrs[1]);
    assert(last_notify_len == 4);
    assert(last_notify_data[0] == 1 && last_notify_data[1] == 1 &&
           last_notify_data[2] == 60 && last_notify_data[3] == 0);

    /* Unchanged 10s heartbeat is deduplicated. */
    registered_listener(NULL);
    drain_work();
    assert(notify_calls == 1);

    /* Transient notify failure does not suppress retry on next event/heartbeat. */
    peer_state.charging = true;
    notify_rc = -ENOMEM;
    registered_listener(NULL);
    drain_work();
    assert(notify_calls == 2);

    notify_rc = 0;
    registered_listener(NULL);
    drain_work();
    assert(notify_calls == 3);
    assert(last_notify_data[0] == 1 && last_notify_data[1] == 1 &&
           last_notify_data[2] == 60 && last_notify_data[3] == 1);

    /* Disconnect or 35s staleness notifies available=0. */
    peer_available = false;
    registered_listener(NULL);
    drain_work();
    assert(notify_calls == 4);
    assert(last_notify_data[0] == 1 && last_notify_data[1] == 0 &&
           last_notify_data[2] == 0 && last_notify_data[3] == 0);

    /* Repeated unavailable events do not spam. */
    registered_listener(NULL);
    drain_work();
    assert(notify_calls == 4);

    /* Unsubscribe then resubscribe notifies current snapshot even if unchanged. */
    peer_battery_ccc_changed(&zzzz_split_battery.attrs[3], 0);
    registered_listener(NULL);
    drain_work();
    assert(notify_calls == 4);

    peer_battery_ccc_changed(&zzzz_split_battery.attrs[3], BT_GATT_CCC_NOTIFY);
    drain_work();
    assert(notify_calls == 5);
    assert(last_notify_data[0] == 1 && last_notify_data[1] == 0 &&
           last_notify_data[2] == 0 && last_notify_data[3] == 0);
}

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: %s <case>\n", argv[0]);
        return 2;
    }
    if (strcmp(argv[1], "metadata") == 0) {
        test_service_metadata();
    } else if (strcmp(argv[1], "reads") == 0) {
        test_read_snapshots();
    } else if (strcmp(argv[1], "notifications") == 0) {
        test_notifications_lifecycle();
    } else if (strcmp(argv[1], "sources") == 0) {
        test_source_notifications();
    } else {
        fprintf(stderr, "unknown case: %s\n", argv[1]);
        return 2;
    }
    return 0;
}
