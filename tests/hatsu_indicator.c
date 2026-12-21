/* SPDX-License-Identifier: MIT */
/* Run the indicator worker with a simulated RGB driver and split keymap. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define IS_ENABLED(x) (x)
#define CONFIG_ZMK_SPLIT 1
#define CONFIG_SETTINGS 1
#define SETTINGS_STATIC_HANDLER_DEFINE(name, subtree, get, set, commit, save) \
    static int (*settings_commit)(void) = commit
#define CONFIG_ZMK_SPLIT_BLE CONFIG_ZMK_BLE
#ifndef CONFIG_ZMK_SPLIT_ROLE_CENTRAL
#define CONFIG_ZMK_SPLIT_ROLE_CENTRAL 0
#endif
#ifdef CONFIG_HATSU_USB_CHARGER
#define CONFIG_USB_DEVICE_STACK 1
#else
#define CONFIG_USB_DEVICE_STACK 0
#endif
#define CONFIG_ZMK_BATTERY_INDICATOR_COLOR 0x00ff00
#define CONFIG_ZMK_BATTERY_INDICATOR_CHARGING 1
#define CONFIG_ZMK_BATTERY_INDICATOR_LAYER_BRIGHTNESS 35
#define CONFIG_ZMK_BATTERY_INDICATOR_QI_COLOR 0x00ffff
#ifndef CONFIG_ZMK_BLE
#define CONFIG_ZMK_BLE 1
#endif
#define CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY 1
#define CONFIG_ZMK_BATTERY_INDICATOR_LOW_THRESHOLD 20
#define CONFIG_ZMK_BATTERY_INDICATOR_DURATION 5
#define ZMK_KEYMAP_LAYERS_LEN 6
#define DT_HAS_CHOSEN(x) 1
#define DT_CHOSEN(x) x
#define DT_PROP(node, prop) node
#define DT_PROP_BY_IDX(...) 1
#define DT_PROP_LEN(...) 12
#define zmk_battery_indicator_map {0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2}
#define zmk_layer_colors {0, 1, 2, 255, 4, 5}
#define LISTIFY(...) 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11
#define BUILD_ASSERT(x, msg) _Static_assert(x, msg)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define DIV_ROUND_CLOSEST(a, b) (((a) + (b) / 2) / (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define DEVICE_DT_GET(x) NULL
#define LOG_MODULE_DECLARE(...)
#define LOG_ERR(...)
#define K_WORK_DELAYABLE_DEFINE(name, handler) static int name
#define MAX(a,b) ((a) > (b) ? (a) : (b))
typedef int k_timeout_t;
#define K_NO_WAIT 0
#define K_MSEC(x) (x)
#define SYS_INIT(...)
#define ZMK_EVENT_DECLARE(...)
#define ZMK_SUBSCRIPTION(...)
#define ZMK_LISTENER(...)
#define ZMK_EV_EVENT_BUBBLE 0
#define ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL 0
enum zmk_activity_state { ZMK_ACTIVITY_ACTIVE, ZMK_ACTIVITY_IDLE, ZMK_ACTIVITY_SLEEP };
struct zmk_activity_state_changed {
    enum zmk_activity_state state;
};
typedef struct zmk_activity_state_changed zmk_event_t;
typedef int zmk_keymap_layer_id_t;
struct zmk_behavior_binding {
    const char *behavior_dev;
    int param1, param2;
};
struct zmk_behavior_binding_event {
    int layer, position, timestamp, source;
};
struct device;
struct k_work;
static int mock_now, soc, delay_ms = -1, writes, fail_channel = -1;
static uint8_t pwm[12];
#define k_uptime_get() mock_now
static uint8_t zmk_battery_state_of_charge(void) { return soc; }
#define as_zmk_activity_state_changed(e) (e)
#if CONFIG_ZMK_SPLIT_ROLE_CENTRAL
static bool layer;
static int sends, relayed;
#if CONFIG_ZMK_BLE
static bool mock_connected, unbonded;
static int index_id;
#endif
enum zmk_transport { ZMK_TRANSPORT_NONE, ZMK_TRANSPORT_USB, ZMK_TRANSPORT_BLE };
static struct { enum zmk_transport transport; } selected;
static enum zmk_transport preferred = ZMK_TRANSPORT_USB;
#define zmk_endpoint_get_preferred_transport() preferred
#define zmk_endpoint_get_selected() selected
#define zmk_ble_active_profile_index() index_id
#define zmk_ble_active_profile_is_connected() mock_connected
#define zmk_ble_active_profile_is_open() unbonded
#define zmk_keymap_layer_active(i) (layer && (i) == 3)
enum { OTHER, LAYER, PROFILE, ENDPOINT, POSITION, PEER };
static int event;
static struct zmk_split_battery_state_changed { bool first_sample; } sample;
#define as_zmk_split_battery_state_changed(e) (event == PEER ? &sample : NULL)
#define as_zmk_layer_state_changed(e) (event == LAYER ? (void *)&event : NULL)
#define as_zmk_position_state_changed(e) (event == POSITION ? &event : NULL)
#define as_zmk_endpoint_changed(e) (event == ENDPOINT ? &event : NULL)
#define as_zmk_ble_active_profile_changed(e) (event == PROFILE ? &event : NULL)
#define zmk_behavior_invoke_binding(b, e, p) ((void)(e), sends++, relayed = (b)->param1, 0)
#else
static struct zmk_split_peripheral_status_changed { bool connected; } link_status;
#define as_zmk_split_peripheral_status_changed(e) ((e) == NULL ? &link_status : NULL)
#endif
static int k_work_reschedule(void *work, int delay) { delay_ms = delay; return 0; }
#define k_work_cancel_delayable(work) (delay_ms = -1)
static int k_work_schedule(void *work, int delay) {
    if (delay_ms >= 0) {
        return 0;
    }
    return k_work_reschedule(work, delay);
}
static int led_set_brightness(const struct device *dev, uint8_t idx, uint8_t value) {
    assert(idx < 12 && value <= 100);
    writes++;
    if (idx == fail_channel) {
        fail_channel = -1;
        return -EIO;
    }
    pwm[idx] = value;
    return 0;
}
#include "src/battery_indicator.c"
#if CONFIG_ZMK_SPLIT_ROLE_CENTRAL
static void fire(int kind) {
    event = kind;
    indicator_event_listener(NULL);
    event = OTHER;
}
#endif
#ifdef CONFIG_HATSU_USB_CHARGER
static enum hatsu_charge_display charge;
enum hatsu_charge_display hatsu_charge_display_get(void) { return charge; }
uint8_t hatsu_charge_percent(void) { return soc; }
#endif

static void check(enum indicator_state state, bool ticking, int green) {
    delay_ms = -1;
    indicator_work_handler(NULL);
    assert(last_state == state && (delay_ms >= 0) == ticking);
    assert(pwm[GREEN] == green);
}
int main(void) {
    const zmk_event_t idle = {ZMK_ACTIVITY_IDLE}, wake = {ZMK_ACTIVITY_ACTIVE};
    soc = 10;
    check(IND_STATE_LOW, false, 0);
    assert(pwm[RED] == 100);
    soc = 80;
    fail_channel = RED;
    indicator_work_handler(NULL);
    assert(last_state == IND_STATE_LOW && pwm[RED] == 100 && !pwm[3]);
    assert(delay_ms > 0 && delay_ms <= 100);
    int failed_writes = writes;
    check(IND_STATE_OFF, false, 0);
    assert(!pwm[RED] && writes == failed_writes + 1);
    /* A persistent fault must stop retrying. A later event can recover. */
    soc = 10;
    for (int attempt = 0; attempt < 4; attempt++) {
        fail_channel = RED;
        check(IND_STATE_LOW, attempt < 3, 0);
        assert(!pwm[RED]);
    }
#if CONFIG_ZMK_SPLIT_ROLE_CENTRAL
    fire(OTHER);
#else
    zmk_battery_indicator_set_remote_layer_color(0);
#endif
    assert(delay_ms == 0);
    check(IND_STATE_LOW, false, 0);
    assert(pwm[RED] == 100);
    /* A new state gets its own retries even during a failed update. */
    soc = 80;
    for (int attempt = 0; attempt < 3; attempt++) {
        fail_channel = RED;
        check(IND_STATE_LOW, true, 0);
    }
    soc = 10;
    fail_channel = 3;
    check(IND_STATE_LOW, true, 0);
    check(IND_STATE_LOW, false, 0);
    assert(pwm[3] == 100);
    for (soc = 80; soc <= 100; soc++) {
        check(IND_STATE_OFF, false, 0);
        assert(!pwm[RED] && !pwm[BLUE]);
    }
    soc = 85;
#ifdef CONFIG_HATSU_USB_CHARGER
    charge = HATSU_CHARGE_PULSE;
    mock_now = 500;
    check(IND_STATE_CHARGING, true, 50);
    assert(pwm[7] == 50 && pwm[10] == 0);
    assert(pwm[BLUE] == 0);
    charge = HATSU_QI_PULSE;
    check(IND_STATE_CHARGING, true, 50);
    assert(pwm[BLUE] == 50 && pwm[8] == 50 && !pwm[11]);
    charge = HATSU_CHARGE_PULSE;
    check(IND_STATE_CHARGING, true, 50);
    assert(!pwm[BLUE] && !pwm[8]);
    charge = HATSU_ON_BATTERY;
#endif
#if CONFIG_ZMK_SPLIT_ROLE_CENTRAL
    selected.transport = ZMK_TRANSPORT_USB;
    fire(ENDPOINT);
    assert(!output_until);
#if CONFIG_ZMK_BLE
    index_id = 1;
    assert(settings_commit() == 0);
    mock_now = 6000;
    mock_connected = true;
    fire(PROFILE);
    assert(!output_until);
#endif
    check(IND_STATE_OFF, false, 0);
#if CONFIG_ZMK_BLE
    fire(POSITION);
#else
    mock_now = OUTPUT_BOOT_SETTLE_MS;
#endif
    charge = HATSU_CHARGE_PULSE;
    layer = true;
    fire(LAYER);
    assert(delay_ms == 25 && sends == 1 && relayed == 255);
    fire(LAYER);
    assert(delay_ms == 25);
    k_work_schedule(&indicator_work, 100);
    assert(delay_ms == 25);
    fire(OTHER);
    assert(delay_ms == 0);
    fire(PEER);
    assert(sends == 1);
    sample.first_sample = true;
    fire(PEER);
    assert(sends == 2 && relayed == 255 && !delay_ms);
#else
    zmk_battery_indicator_set_remote_layer_color(255);
#endif
    check(IND_STATE_LAYER, false, 0);
    assert(pwm[BLUE] == 35);
    int before = writes;
    check(IND_STATE_LAYER, false, 0);
    assert(writes == before);
#if CONFIG_ZMK_SPLIT_ROLE_CENTRAL
#if CONFIG_ZMK_BLE
    preferred = ZMK_TRANSPORT_BLE;
    selected.transport = ZMK_TRANSPORT_BLE;
    mock_connected = true;
    index_id = 2;
    fire(ENDPOINT);
    mock_now += 500;
    check(IND_STATE_OUTPUT, true, 0);
    assert(pwm[8] == 50 && !pwm[6] && !pwm[7] && !pwm[2] && !pwm[5] && !pwm[11]);
    mock_now += 500;
    check(IND_STATE_OUTPUT, true, 0);
    assert(pwm[8] == 100);
    mock_now += 1000;
    check(IND_STATE_LAYER, false, 0);
    /* A profile event can be followed by a nested USB fallback event. */
    index_id = 1;
    mock_connected = false;
    fire(PROFILE);
    selected.transport = ZMK_TRANSPORT_USB;
    fire(ENDPOINT);
    mock_now += 500;
    check(IND_STATE_OUTPUT, true, 0);
    assert(pwm[3] == 50 && pwm[4] == 50 && pwm[5] == 50);
    mock_connected = true;
    int expiry = output_until;
    fire(PROFILE);
    selected.transport = ZMK_TRANSPORT_BLE;
    fire(ENDPOINT);
    assert(output_until == expiry);
    mock_now += 500;
    check(IND_STATE_OUTPUT, true, 0);
    assert(!pwm[3] && !pwm[4] && pwm[5] == 100);
    mock_now += 6000;
    mock_connected = false;
    selected.transport = ZMK_TRANSPORT_USB;
    fire(ENDPOINT);
    fire(PROFILE);
    check(IND_STATE_LAYER, false, 0);
    preferred = ZMK_TRANSPORT_USB;
    mock_connected = true;
    fire(PROFILE);
    check(IND_STATE_LAYER, false, 0);
    mock_connected = false;
    fire(PROFILE);
    check(IND_STATE_LAYER, false, 0);
    index_id = 2;
    fire(PROFILE);
    mock_now += 500;
    check(IND_STATE_OUTPUT, true, 0);
    assert(pwm[6] == 50 && pwm[7] == 50 && pwm[8] == 50);
    unbonded = true;
    index_id = 3;
    fire(PROFILE);
    check(IND_STATE_OUTPUT, true, 0);
    assert(pwm[9] == 100 && !pwm[10] && !pwm[11]);
    index_id = 4;
    fire(PROFILE);
    check(IND_STATE_OUTPUT, true, 0);
    assert(pwm[0] == 100 && pwm[9] == 100 && !pwm[3] && !pwm[6]);
    preferred = ZMK_TRANSPORT_BLE;
    selected.transport = ZMK_TRANSPORT_BLE;
    mock_connected = true;
    unbonded = false;
    fire(ENDPOINT);
    mock_now += 1000;
    check(IND_STATE_OUTPUT, true, 0);
    assert(pwm[2] == 100 && pwm[11] == 100 && !pwm[5] && !pwm[8]);
    mock_now += 1000;
    selected.transport = ZMK_TRANSPORT_NONE;
    mock_connected = false;
    fire(ENDPOINT);
    fire(PROFILE);
    check(IND_STATE_LAYER, false, 0);
    selected.transport = ZMK_TRANSPORT_BLE;
    mock_connected = true;
    fire(ENDPOINT);
    fire(PROFILE);
    check(IND_STATE_LAYER, false, 0);
#else
    selected.transport = ZMK_TRANSPORT_NONE;
    fire(ENDPOINT);
#endif
    preferred = ZMK_TRANSPORT_USB;
    selected.transport = ZMK_TRANSPORT_USB;
    fire(ENDPOINT);
    mock_now += 1999;
    check(IND_STATE_OUTPUT, true, 100);
    assert(delay_ms == 1 && pwm[4] == 100 && pwm[7] == 100 && pwm[10] == 100);
    mock_now++;
    check(IND_STATE_LAYER, false, 0);
    fire(ENDPOINT);
#endif
    zmk_battery_indicator_show();
    check(IND_STATE_BAT_BAR, true, 100);
    assert(!pwm[10]);
    mock_now += 5001;
    check(IND_STATE_LAYER, false, 0);
#if CONFIG_ZMK_SPLIT_ROLE_CENTRAL
    /* GLOBAL success does not guarantee delivery. A lost clear must be
     * sent again at idle even when the central still sees the base layer. */
    layer = false;
    fire(LAYER);
    assert(sends == 3 && !relayed);
    fire(LAYER);
    assert(sends == 3);
#endif
    indicator_event_listener(&idle);
#if CONFIG_ZMK_SPLIT_ROLE_CENTRAL
    assert(sends == 4 && !relayed);
    indicator_event_listener(&wake);
    assert(sends == 5 && !relayed);
    layer = true;
    fire(LAYER);
    assert(sends == 6 && relayed == 255);
    indicator_event_listener(&idle);
    assert(sends == 7 && !relayed);
    mock_now = 32500;
    check(IND_STATE_CHARGING, true, 50);
    soc = 0;
    mock_now += 500;
    check(IND_STATE_CHARGING, true, 100);
    assert(pwm[4] == 0);
    charge = HATSU_CHARGE_GREEN;
    check(IND_STATE_FULL, false, 100);
    assert(pwm[10] == 100);
    charge = HATSU_POWERED;
    check(IND_STATE_OFF, false, 0);
    charge = HATSU_ON_BATTERY;
    check(IND_STATE_OFF, false, 0);
#else
    check(IND_STATE_LAYER, false, 0);
    zmk_battery_indicator_show();
    check(IND_STATE_BAT_BAR, true, 100);
    mock_now += 5000;
    check(IND_STATE_LAYER, false, 0);
    link_status.connected = false;
    indicator_event_listener(NULL);
    assert(delay_ms == 0);
    check(IND_STATE_OFF, false, 0);
    link_status.connected = true;
    indicator_event_listener(NULL);
    check(IND_STATE_OFF, false, 0);
    zmk_battery_indicator_set_remote_layer_color(255);
    assert(delay_ms == 0);
#endif
    indicator_event_listener(&wake);
    check(IND_STATE_LAYER, false, 0);
    const zmk_event_t sleep = {ZMK_ACTIVITY_SLEEP};
    soc = 85;
    zmk_battery_indicator_show();
    check(IND_STATE_BAT_BAR, true, 100);
    fail_channel = GREEN;
    indicator_event_listener(&sleep);
    /* Poweroff runs on this same queue before another worker can run. */
    assert(delay_ms == -1);
    for (int i = 0; i < 12; i++) assert(!pwm[i]);
#if CONFIG_ZMK_SPLIT_ROLE_CENTRAL
    assert(sends == 9 && !relayed);
    fire(ENDPOINT);
    assert(!output_until);
#endif
    check(IND_STATE_OFF, false, 0);
}
