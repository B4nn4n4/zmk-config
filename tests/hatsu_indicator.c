/* SPDX-License-Identifier: MIT */
/* Run the indicator worker with a simulated RGB driver and split keymap. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define IS_ENABLED(x) (x)
#define CONFIG_ZMK_SPLIT 1
#ifdef CONFIG_HATSU_USB_CHARGER
#define CONFIG_ZMK_SPLIT_ROLE_CENTRAL 1
#define CONFIG_ZMK_PASSKEY_BLE 1
typedef int atomic_t;
#define atomic_get(p) (*(p))
#define atomic_set(p, v) (*(p) = (v))
#define CONFIG_USB_DEVICE_STACK 1
#else
#define CONFIG_ZMK_SPLIT_ROLE_CENTRAL 0
#define CONFIG_USB_DEVICE_STACK 0
#endif
#define CONFIG_ZMK_BATTERY_INDICATOR_COLOR 0x00ff00
#define CONFIG_ZMK_BATTERY_INDICATOR_CHARGING 1
#define CONFIG_ZMK_BATTERY_INDICATOR_HIGH_THRESHOLD 80
#define CONFIG_ZMK_BATTERY_INDICATOR_LOW_THRESHOLD 20
#define CONFIG_ZMK_BATTERY_INDICATOR_DURATION 5
#define ZMK_KEYMAP_LAYERS_LEN 7
#define DT_HAS_CHOSEN(x) 1
#define DT_CHOSEN(x) x
#define DT_PROP(node, prop) node
#define DT_PROP_BY_IDX(...) 1
#define DT_PROP_LEN(...) 12
#define zmk_battery_indicator_map {0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2}
#define zmk_layer_colors {0, 1, 2, 3, 255, 5, 6}
#define LISTIFY(...) 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11
#define BUILD_ASSERT(x, msg) _Static_assert(x, msg)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define DIV_ROUND_CLOSEST(a, b) (((a) + (b) / 2) / (b))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define DEVICE_DT_GET(x) NULL
#define LOG_MODULE_DECLARE(...)
#define LOG_ERR(...)
#define K_WORK_DEFINE(...)
#define K_TIMER_DEFINE(...)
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
struct k_timer;
static int now, soc;
static bool timer_on, layer;
static uint8_t pwm[12];
#define k_timer_start(...) (timer_on = true)
#define k_timer_stop(...) (timer_on = false)
#define k_uptime_get() now
#define zmk_keymap_layer_active(i) (layer && (i) == 4)
static uint8_t zmk_battery_state_of_charge(void) { return soc; }
#define as_zmk_activity_state_changed(e) (e)
#define as_zmk_layer_state_changed(e) NULL
#define zmk_behavior_invoke_binding(b, e, p) ((void)(b), (void)(e), 0)
static int k_work_submit_to_queue(void *q, void *w) { return 0; }
#define zmk_workqueue_lowprio_work_q() NULL
static struct k_work *indicator_work;
static int led_set_brightness(const struct device *dev, uint8_t idx, uint8_t value) {
    assert(idx < 12 && value <= 100);
    pwm[idx] = value;
    return 0;
}
#include "src/battery_indicator.c"
#ifdef CONFIG_HATSU_USB_CHARGER
static enum hatsu_charge_display charge;
enum hatsu_charge_display hatsu_charge_display_get(void) { return charge; }
uint8_t hatsu_charge_percent(void) { return soc; }
#endif

static void check(enum indicator_state state, bool ticking, int green) {
    indicator_work_handler(NULL);
    assert(last_state == state && timer_on == ticking);
    assert(pwm[GREEN] == green);
}
int main(void) {
    const zmk_event_t idle = {ZMK_ACTIVITY_IDLE}, wake = {ZMK_ACTIVITY_ACTIVE};
    soc = 10;
    check(IND_STATE_LOW, false, 0);
    assert(pwm[RED] == 100);
    soc = 85;
    check(IND_STATE_FULL, false, 100);
#ifdef CONFIG_HATSU_USB_CHARGER
    charge = HATSU_CHARGE_PULSE;
    tick = 5;
    check(IND_STATE_CHARGING, true, 50);
    assert(pwm[7] == 50 && pwm[10] == 0);
    layer = true;
    passkey_reset_indicator(true);
    tick = 0;
    check(IND_STATE_RESET, true, 0);
    assert(pwm[RED] == 100);
    tick = 3;
    check(IND_STATE_RESET, true, 100);
    assert(pwm[BLUE] == 100 && pwm[RED] == 100);
    passkey_reset_indicator(false);
    tick = 5;
#else
    zmk_battery_indicator_set_remote_layer_color(255);
#endif
    check(IND_STATE_LAYER, false, 0);
    assert(pwm[BLUE] == 100);
    zmk_battery_indicator_show();
    check(IND_STATE_BAT_BAR, true, 100);
    now = 5001;
    check(IND_STATE_LAYER, false, 0);
    indicator_event_listener(&idle);
#ifdef CONFIG_HATSU_USB_CHARGER
    check(IND_STATE_CHARGING, true, 50);
    soc = 0;
    tick = 10;
    check(IND_STATE_CHARGING, true, 100);
    assert(pwm[4] == 0);
    charge = HATSU_CHARGE_GREEN;
    check(IND_STATE_FULL, false, 100);
    assert(pwm[10] == 100);
    charge = HATSU_POWERED;
    check(IND_STATE_OFF, false, 0);
    charge = HATSU_ON_BATTERY;
#endif
    check(IND_STATE_OFF, false, 0);
    indicator_event_listener(&wake);
    check(IND_STATE_LAYER, false, 0);
    activity_state = ZMK_ACTIVITY_SLEEP;
    check(IND_STATE_OFF, false, 0);
}
