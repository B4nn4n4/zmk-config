/*
 * Copyright (c) 2021 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/led.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

#include <zephyr/logging/log.h>

#include <drivers/behavior.h>

#ifdef CONFIG_HATSU_USB_CHARGER
#include <zmk/hatsu_charger.h>
#endif
#include <zmk/activity.h>
#include <zmk/battery.h>
#include <zmk/keymap.h>
#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/battery_state_changed.h>
#include <zmk/events/activity_state_changed.h>
#define KEYMAP_LOCAL (!IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))
#if KEYMAP_LOCAL
#include <zmk/events/layer_state_changed.h>
#include <zmk/endpoints.h>
#include <zmk/events/endpoint_changed.h>
#if IS_ENABLED(CONFIG_ZMK_BLE)
#include <zephyr/settings/settings.h>
#include <zmk/ble.h>
#include <zmk/events/ble_active_profile_changed.h>
#endif
#elif IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
#include <zmk/events/split_peripheral_status_changed.h>
#endif
#include <zmk/events/usb_conn_state_changed.h>
#if IS_ENABLED(CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY)
#include <zmk/events/split_battery_state_changed.h>
#endif
#include <zmk/events/position_state_changed.h>

#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
#include <zmk/usb.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define RED 0
#define GREEN 1
#define BLUE 2

#define COLOR_BAT CONFIG_ZMK_BATTERY_INDICATOR_COLOR
#define COLOR_LOW 0xFF0000

#define TICK_MS 100
#define MAX_RENDER_RETRIES 3
#define PULSE_PERIOD_TICKS 20

static const struct device *const battery_indicator_dev =
    DEVICE_DT_GET(DT_CHOSEN(zmk_battery_indicator));

BUILD_ASSERT(DT_HAS_CHOSEN(zmk_battery),
             "CONFIG_ZMK_BATTERY_INDICATOR is enabled but no zmk,battery chosen node found");

BUILD_ASSERT(
    DT_HAS_CHOSEN(zmk_battery_indicator_map),
    "CONFIG_ZMK_BATTERY_INDICATOR is enabled but no zmk,battery-indicator-map chosen node found");

#define BATTERY_IND_NUM_LEDS DT_PROP_LEN(DT_CHOSEN(zmk_battery_indicator_map), led_channels)

BUILD_ASSERT(BATTERY_IND_NUM_LEDS % 3 == 0,
             "zmk,battery-indicator-map must have three channels per RGB LED");

#define NUM_RGB_LEDS (BATTERY_IND_NUM_LEDS / 3)

BUILD_ASSERT(NUM_RGB_LEDS == 4, "battery indicator patterns expect exactly 4 RGB LEDs");

#define GET_LED_CHANNEL_ORDINAL(idx, node_id) DT_NODE_CHILD_IDX(DT_PHANDLE_BY_IDX(node_id, led_channels, idx))

static const uint8_t battery_indicator_map_array[] = {LISTIFY(
    BATTERY_IND_NUM_LEDS, GET_LED_CHANNEL_ORDINAL, (, ), DT_CHOSEN(zmk_battery_indicator_map))};

static const uint8_t battery_indicator_color_map[] =
    DT_PROP(DT_CHOSEN(zmk_battery_indicator_map), colors);

#define LAYER_COLORS_ENABLED DT_HAS_CHOSEN(zmk_layer_colors)

#if LAYER_COLORS_ENABLED
static const uint32_t layer_color_table[] = DT_PROP(DT_CHOSEN(zmk_layer_colors), colors);

BUILD_ASSERT(ARRAY_SIZE(layer_color_table) == ZMK_KEYMAP_LAYERS_LEN,
             "zmk,layer-colors table length must match keymap layers");
BUILD_ASSERT(DT_PROP_BY_IDX(DT_CHOSEN(zmk_layer_colors), colors, 1) != 0 &&
                 DT_PROP_BY_IDX(DT_CHOSEN(zmk_layer_colors), colors, 2) != 0 &&
                 DT_PROP_BY_IDX(DT_CHOSEN(zmk_layer_colors), colors, 3) != 0 &&
                 DT_PROP_BY_IDX(DT_CHOSEN(zmk_layer_colors), colors, 4) != 0 &&
                 DT_PROP_BY_IDX(DT_CHOSEN(zmk_layer_colors), colors, 5) != 0,
             "layer indicator colors missing from devicetree");
#endif

enum indicator_state {
    IND_STATE_OFF,
    IND_STATE_BAT_BAR,
#if KEYMAP_LOCAL
    IND_STATE_OUTPUT,
#endif
    IND_STATE_LOW,
    IND_STATE_LAYER,
    IND_STATE_FULL,
    IND_STATE_CHARGING,
};

static enum indicator_state last_state = IND_STATE_OFF;
static enum zmk_activity_state activity_state = ZMK_ACTIVITY_ACTIVE;
static int64_t bat_show_until;
#if KEYMAP_LOCAL
#define OUTPUT_MS 2000
#define OUTPUT_BOOT_SETTLE_MS 5000
static bool key_seen;
static bool output_usb;
static int64_t output_until;
#endif
static uint32_t layer_color;
static uint32_t charging_color = COLOR_BAT;

#if !KEYMAP_LOCAL
// Mirrored from the central by the lc behavior on split peripherals.
static uint32_t remote_layer_color;
#endif

static int set_led(uint8_t led, uint32_t color, uint8_t brightness) {
    int err = 0;

    for (int c = 0; c < 3; c++) {
        int i = led * 3 + c;
        uint32_t component;

        if (battery_indicator_color_map[i] == RED) {
            component = (color >> 16) & 0xFF;
        } else if (battery_indicator_color_map[i] == GREEN) {
            component = (color >> 8) & 0xFF;
        } else if (battery_indicator_color_map[i] == BLUE) {
            component = color & 0xFF;
        } else {
            LOG_ERR("Invalid color map value: %d", battery_indicator_color_map[i]);
            return -EINVAL;
        }

        /* Both color and pulse are 8-bit. Zephyr's LED API takes percent. */
        uint8_t percent = DIV_ROUND_CLOSEST(component * brightness * 100U, 255U * 255U);
        static uint8_t cached[BATTERY_IND_NUM_LEDS] = {[0 ... BATTERY_IND_NUM_LEDS - 1] = 255};
        if (cached[i] == percent) {
            continue;
        }
        int rc = led_set_brightness(battery_indicator_dev, battery_indicator_map_array[i], percent);
        if (rc) {
            err = rc;
        } else {
            cached[i] = percent;
        }
    }

    return err;
}

static int set_all_leds(uint32_t color, uint8_t brightness) {
    int err = 0;

    for (int i = 0; i < NUM_RGB_LEDS; i++) {
        int rc = set_led(i, color, brightness);
        if (rc) {
            err = rc;
        }
    }

    return err;
}

static int set_bar_leds(uint32_t color, uint8_t bar_length, uint8_t brightness) {
    int err = 0;

    for (int i = 0; i < NUM_RGB_LEDS; i++) {
        int rc = set_led(i, color, i < bar_length ? brightness : 0);
        if (rc) {
            err = rc;
        }
    }

    return err;
}

static uint8_t pulse_brightness(uint32_t tick) {
    uint32_t phase = tick % PULSE_PERIOD_TICKS;

    if (phase <= PULSE_PERIOD_TICKS / 2) {
        return phase * 255 / (PULSE_PERIOD_TICKS / 2);
    }

    return (PULSE_PERIOD_TICKS - phase) * 255 / (PULSE_PERIOD_TICKS / 2);
}

#if KEYMAP_LOCAL
static enum zmk_transport last_transport;
static enum zmk_transport last_preference;
#if IS_ENABLED(CONFIG_ZMK_BLE)
static int last_profile;

#if IS_ENABLED(CONFIG_SETTINGS)
/* ZMK restores the saved index after SYS_INIT, without a profile event. */
static int remember_saved_profile(void) {
    last_profile = zmk_ble_active_profile_index();
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(hatsu_rgb, "hatsu_rgb", NULL, NULL, remember_saved_profile, NULL);
#endif
#endif

static void update_output(void) {
    enum zmk_transport transport = zmk_endpoint_get_selected().transport;
    enum zmk_transport preference = zmk_endpoint_get_preferred_transport();
    /* A BLE link can cycle through NONE or fall back to USB. Neither
     * should override a profile flash or restart it on reconnect. */
    bool ble_fallback = preference == ZMK_TRANSPORT_BLE && preference == last_preference &&
                        last_transport != ZMK_TRANSPORT_NONE;
    bool switched = !ble_fallback && transport != last_transport &&
                    (transport == ZMK_TRANSPORT_USB ||
                     (transport == ZMK_TRANSPORT_BLE && last_transport == ZMK_TRANSPORT_USB));
    last_transport = transport;
    last_preference = preference;
    bool profile_changed = false;
#if IS_ENABLED(CONFIG_ZMK_BLE)
    int profile = zmk_ble_active_profile_index();
    profile_changed = profile != last_profile;
    last_profile = profile;
#endif
    int64_t now = k_uptime_get();
    if ((switched || profile_changed) && (key_seen || now >= OUTPUT_BOOT_SETTLE_MS)) {
        /* Selecting an open profile may also cause an endpoint fallback to USB. */
        output_usb = !profile_changed && transport == ZMK_TRANSPORT_USB;
        output_until = now + OUTPUT_MS;
    }
}

static int render_output(void) {
    if (output_usb) {
        return set_all_leds(0x00FF00, 255);
    }
#if IS_ENABLED(CONFIG_ZMK_BLE)
    // ZMK reports NONE when an open or disconnected profile has no ready endpoint.
    int index = zmk_ble_active_profile_index();
    bool connected = zmk_ble_active_profile_is_connected();
    bool open = !connected && zmk_ble_active_profile_is_open();
    uint32_t color = connected ? 0x0000FF : open ? COLOR_LOW : 0xFFFFFF;
    uint32_t elapsed = OUTPUT_MS - (output_until - k_uptime_get());
    uint8_t brightness = open ? 255 : pulse_brightness(elapsed / TICK_MS);
    int err = 0;
    for (int i = 0; i < NUM_RGB_LEDS; i++) {
        bool lit = index == 4 ? (i == 0 || i == NUM_RGB_LEDS - 1) : i == index;
        int rc = set_led(i, color, lit ? brightness : 0);
        if (rc) {
            err = rc;
        }
    }
    return err;
#else
    return set_all_leds(0, 0);
#endif
}

static uint32_t highest_layer_color(void) {
#if LAYER_COLORS_ENABLED
    int max = MIN(ARRAY_SIZE(layer_color_table), ZMK_KEYMAP_LAYERS_LEN);

    for (int i = max - 1; i >= 0; i--) {
        if (layer_color_table[i] != 0 && zmk_keymap_layer_active((zmk_keymap_layer_id_t)i)) {
            return layer_color_table[i];
        }
    }
#endif
    return 0;
}

#endif

static enum indicator_state evaluate_state(void) {
    if (activity_state == ZMK_ACTIVITY_SLEEP) {
        return IND_STATE_OFF;
    }

    const bool active = activity_state == ZMK_ACTIVITY_ACTIVE;
    if ((active || !KEYMAP_LOCAL) && k_uptime_get() < bat_show_until) {
        return IND_STATE_BAT_BAR;
    }

#if KEYMAP_LOCAL
    if (k_uptime_get() < output_until) {
        return IND_STATE_OUTPUT;
    }
    layer_color = active ? highest_layer_color() : 0;
#else
    layer_color = remote_layer_color;
#endif
    if (layer_color) {
        return IND_STATE_LAYER;
    }

#if defined(CONFIG_HATSU_USB_CHARGER) && IS_ENABLED(CONFIG_ZMK_BATTERY_INDICATOR_CHARGING)
    /* Qi pulses through the startup check and idle. The solid bar means
     * the 80% threshold was reached, independently of charge termination. */
    switch (hatsu_charge_display_get()) {
    case HATSU_QI_PULSE:
        charging_color = CONFIG_ZMK_BATTERY_INDICATOR_QI_COLOR;
        return IND_STATE_CHARGING;
    case HATSU_CHARGE_PULSE:
        charging_color = COLOR_BAT;
        return IND_STATE_CHARGING;
    case HATSU_CHARGE_GREEN:
        return IND_STATE_FULL;
    case HATSU_POWERED:
        return IND_STATE_OFF;
    case HATSU_ON_BATTERY:
        break;
    }
#endif
    if (!active)
        return IND_STATE_OFF;

    uint8_t soc = zmk_battery_state_of_charge();

#if IS_ENABLED(CONFIG_USB_DEVICE_STACK) && IS_ENABLED(CONFIG_ZMK_BATTERY_INDICATOR_CHARGING) && \
    !defined(CONFIG_HATSU_USB_CHARGER)
    // Charging outranks low-batt red so the bar shows charge progress while plugged
    // in; unplug and a <20% cell goes back to solid red.
    if (zmk_usb_is_powered()) {
        return IND_STATE_CHARGING;
    }
#endif

    if (soc < CONFIG_ZMK_BATTERY_INDICATOR_LOW_THRESHOLD) {
        return IND_STATE_LOW;
    }

    return IND_STATE_OFF;
}

static bool state_needs_ticks(enum indicator_state state) {
#if KEYMAP_LOCAL
    if (state == IND_STATE_OUTPUT) {
        return true;
    }
#endif
    return state == IND_STATE_BAT_BAR || state == IND_STATE_CHARGING;
}

static int render(enum indicator_state state) {
    uint8_t soc = zmk_battery_state_of_charge();
#ifdef CONFIG_HATSU_USB_CHARGER
    if (state == IND_STATE_CHARGING)
        soc = hatsu_charge_percent();
#endif
    uint8_t bar_length = ((uint32_t)soc * NUM_RGB_LEDS) / 100;

    if ((soc > 0 || state == IND_STATE_CHARGING) && bar_length == 0) {
        bar_length = 1;
    }

    switch (state) {
    case IND_STATE_OFF:
        return set_all_leds(0, 0);
    case IND_STATE_BAT_BAR:
        return set_bar_leds(COLOR_BAT, bar_length, 255);
#if KEYMAP_LOCAL
    case IND_STATE_OUTPUT:
        return render_output();
#endif
    case IND_STATE_LOW:
        return set_all_leds(COLOR_LOW, 255);
    case IND_STATE_LAYER:
        return set_all_leds(layer_color, DIV_ROUND_CLOSEST(
            CONFIG_ZMK_BATTERY_INDICATOR_LAYER_BRIGHTNESS * 255U, 100U));
    case IND_STATE_FULL:
        return set_all_leds(COLOR_BAT, 255);
    case IND_STATE_CHARGING:
        return set_bar_leds(charging_color, bar_length, pulse_brightness(k_uptime_get() / TICK_MS));
    }
    return -EINVAL;
}

static void indicator_work_handler(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(indicator_work, indicator_work_handler);

static void indicator_work_handler(struct k_work *work) {
    static unsigned int retries;
    static enum indicator_state retry_state;
    enum indicator_state state = evaluate_state();
    int err = 0;
    if (state != IND_STATE_OFF || last_state != IND_STATE_OFF) {
        err = render(state);
        // Even a partial non-off frame needs clearing on the next transition.
        if (!err || state != IND_STATE_OFF) {
            last_state = state;
        }
    }
    /* Animated frames already retry on the next tick. */
    if (state != retry_state) {
        retries = 0;
        retry_state = state;
    }
    if (err && !state_needs_ticks(state) && retries < MAX_RENDER_RETRIES) {
        retries++;
        k_work_schedule(&indicator_work, K_MSEC(TICK_MS));
        return;
    }
    retries = 0;
    if (state_needs_ticks(state)) {
        int64_t now = k_uptime_get();
        int delay = TICK_MS;
#if KEYMAP_LOCAL
        if (state == IND_STATE_OUTPUT) {
            delay = MIN(delay, output_until - now);
        }
#endif
        if (state == IND_STATE_BAT_BAR) {
            delay = MIN(delay, bat_show_until - now);
        }
        // Preserve any earlier update requested while rendering.
        k_work_schedule(&indicator_work, K_MSEC(MAX(delay, 0)));
    }
}

void zmk_battery_indicator_set_remote_layer_color(uint32_t color) {
#if !KEYMAP_LOCAL
    remote_layer_color = color;
    k_work_reschedule(&indicator_work, K_NO_WAIT);
#endif
}

#if KEYMAP_LOCAL && LAYER_COLORS_ENABLED && IS_ENABLED(CONFIG_ZMK_SPLIT)
// Invokes the hidden GLOBAL `lc` behavior; the central-side invocation fans out over
// the split transport to every peripheral (and runs locally), mirroring layer colors.
static int send_remote_layer_color(uint32_t color) {
    const struct zmk_behavior_binding binding = {
        .behavior_dev = "lc",
        .param1 = color,
        .param2 = 0,
    };
    const struct zmk_behavior_binding_event event = {
        .layer = 0,
        .position = 0,
        .timestamp = k_uptime_get(),
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
        .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
#endif
    };
    int err = zmk_behavior_invoke_binding(&binding, event, true);
    if (err) {
        LOG_ERR("Failed to relay layer color: %d", err);
    }
    return err;
}
#endif

int zmk_battery_indicator_show(void) {
    bat_show_until = k_uptime_get() + CONFIG_ZMK_BATTERY_INDICATOR_DURATION * 1000;
    return k_work_reschedule(&indicator_work, K_NO_WAIT);
}

static int indicator_event_listener(const zmk_event_t *eh) {
    const struct zmk_activity_state_changed *activity_ev = as_zmk_activity_state_changed(eh);

    k_timeout_t delay = K_NO_WAIT;
    if (activity_ev) {
        activity_state = activity_ev->state;
    }

#if KEYMAP_LOCAL
    // Ignore enumeration and automatic reconnects while boot settles. A key
    // event ends the grace period so early manual switches still get feedback.
    if (as_zmk_position_state_changed(eh) != NULL) {
        key_seen = true;
        return ZMK_EV_EVENT_BUBBLE;
    }
    bool endpoint_event = as_zmk_endpoint_changed(eh) != NULL;
    bool profile_event = false;
#if IS_ENABLED(CONFIG_ZMK_BLE)
    profile_event = as_zmk_ble_active_profile_changed(eh) != NULL;
#endif
    if (activity_state == ZMK_ACTIVITY_SLEEP) {
        output_until = 0;
    } else if (endpoint_event || profile_event) {
        update_output();
    }
#elif IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
    const struct zmk_split_peripheral_status_changed *status =
        as_zmk_split_peripheral_status_changed(eh);
    if (status && !status->connected) {
        remote_layer_color = 0;
    }
#endif

#if KEYMAP_LOCAL && LAYER_COLORS_ENABLED && IS_ENABLED(CONFIG_ZMK_SPLIT)
    // Relay on layer changes, on wake from idle, and when a peripheral reconnects
    // (it missed every update while asleep). The layer-state event implementation is
    // only compiled into the central build, so these references must stay in this
    // guard or the peripheral link fails.
    const struct zmk_layer_state_changed *layer_ev = as_zmk_layer_state_changed(eh);
    static bool last_sent_valid;
    static uint32_t last_sent_color;
    bool reconnect = false;
#if IS_ENABLED(CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY)
    const struct zmk_split_battery_state_changed *peer = as_zmk_split_battery_state_changed(eh);
    if (peer && !peer->first_sample) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    reconnect = peer && peer->first_sample;
#endif
    if (layer_ev || activity_ev || reconnect) {
        uint32_t color = activity_state == ZMK_ACTIVITY_ACTIVE ? highest_layer_color() : 0;
        /* GLOBAL success only confirms local execution. Resend on activity
         * transitions and reconnect to recover missed BLE writes. */
        if (layer_ev && last_sent_valid && color == last_sent_color) {
            return ZMK_EV_EVENT_BUBBLE;
        }
        last_sent_valid = send_remote_layer_color(color) == 0;
        last_sent_color = color;
        if (layer_ev && last_sent_valid) {
            delay = K_MSEC(25);
        }
    }
#endif

    if (activity_ev && activity_ev->state == ZMK_ACTIVITY_SLEEP) {
        /* ZMK suspends SPI and powers off before the system queue runs again. */
        k_work_cancel_delayable(&indicator_work);
        bat_show_until = 0;
        for (int attempt = 0; attempt <= MAX_RENDER_RETRIES; attempt++) {
            if (!render(IND_STATE_OFF)) {
                last_state = IND_STATE_OFF;
                break;
            }
        }
    } else if (activity_state != ZMK_ACTIVITY_SLEEP) {
        k_work_reschedule(&indicator_work, delay);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(battery_indicator, indicator_event_listener);
#if KEYMAP_LOCAL
ZMK_SUBSCRIPTION(battery_indicator, zmk_layer_state_changed);
ZMK_SUBSCRIPTION(battery_indicator, zmk_endpoint_changed);
ZMK_SUBSCRIPTION(battery_indicator, zmk_position_state_changed);
#if IS_ENABLED(CONFIG_ZMK_BLE)
ZMK_SUBSCRIPTION(battery_indicator, zmk_ble_active_profile_changed);
#endif
#if LAYER_COLORS_ENABLED && IS_ENABLED(CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY)
ZMK_SUBSCRIPTION(battery_indicator, zmk_split_battery_state_changed);
#endif
#elif IS_ENABLED(CONFIG_ZMK_SPLIT_BLE)
ZMK_SUBSCRIPTION(battery_indicator, zmk_split_peripheral_status_changed);
#endif
ZMK_SUBSCRIPTION(battery_indicator, zmk_battery_state_changed);
#ifdef CONFIG_HATSU_USB_CHARGER
ZMK_SUBSCRIPTION(battery_indicator, hatsu_charge_changed);
#endif
ZMK_SUBSCRIPTION(battery_indicator, zmk_activity_state_changed);
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
ZMK_SUBSCRIPTION(battery_indicator, zmk_usb_conn_state_changed);
#endif

static int zmk_battery_indicator_init(void) {
    return k_work_reschedule(&indicator_work, K_NO_WAIT);
}

SYS_INIT(zmk_battery_indicator_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
