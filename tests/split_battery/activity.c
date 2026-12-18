/* Host stand-in for the upstream catch-all listener in ZMK's activity.c. */
#include <assert.h>
#include <zephyr/input/input.h>

const struct device test_devices[3] = {{0}, {1}, {2}};
static int activity_count;

static void activity_input_listener(struct input_event *ev, void *user_data) {
    assert(ev->dev == &test_devices[unrelated_device] && user_data == NULL);
    activity_count++;
}

INPUT_CALLBACK_DEFINE(NULL, activity_input_listener, NULL);

int main(void) {
    struct input_event event = {
        .type = INPUT_EV_MSC,
        .dev = &test_devices[CONFIG_ZMK_SPLIT_ROLE_CENTRAL ? split_battery_proxy : telemetry_source],
    };
    for (int seconds = 0; seconds <= 7200; seconds += 10) {
        registered_input_callback.callback(&event, NULL);
    }
    assert(activity_count == 0);
    event.dev = &test_devices[unrelated_device];
    registered_input_callback.callback(&event, NULL);
    event.type = 2; /* ordinary pointing motion */
    registered_input_callback.callback(&event, NULL);
    assert(activity_count == 2);
}
