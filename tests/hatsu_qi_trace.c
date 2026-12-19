/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

struct device {
    int ready;
};
struct gpio_callback {};
struct k_work {};
struct k_spinlock {
    int taken;
};
typedef int k_spinlock_key_t;
typedef uint32_t gpio_port_value_t, gpio_port_pins_t;
static const struct device dev = {1};
static uint32_t mock_levels, cycle, enabled, inputs;
static int rescheduled, fail_pin;
#define DEVICE_DT_GET(x) (&dev)
#define device_is_ready(d) ((d)->ready)
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define GPIO_INT_DISABLE 0
#define GPIO_DISCONNECTED 0
#define GPIO_INPUT 1
#define GPIO_INT_EDGE_BOTH 2
#define gpio_port_get_raw(dev, out) (*(out) = mock_levels, 0)
#define gpio_init_callback(cb, fn, mask) ((void)(cb))
#define gpio_add_callback(port, cb) 0
#define gpio_remove_callback(port, cb) ((void)(cb))
#define k_spin_lock(l) ((l)->taken = 1)
#define k_spin_unlock(l, key) ((l)->taken -= key)
#define k_cycle_get_32() cycle
#define k_cyc_to_us_floor64(t) ((uint64_t)(t) * 1000000 / 32768)
#define K_WORK_DELAYABLE_DEFINE(name, fn) int name
#define k_work_schedule(w, t) ((void)(w), 1)
#define k_work_reschedule(w, t) (++rescheduled)
#define SYS_INIT(...)
static int gpio_pin_configure(const struct device *d, int pin, int mode) {
    assert(mode == GPIO_INPUT || mode == GPIO_DISCONNECTED);
    if (mode)
        inputs |= BIT(pin);
    else
        inputs &= ~BIT(pin);
    return 0;
}
static int gpio_pin_interrupt_configure(const struct device *d, int pin, int mode) {
    if (mode && pin == fail_pin)
        return -ENOMEM;
    if (mode)
        enabled |= BIT(pin);
    else
        enabled &= ~BIT(pin);
    return 0;
}
static void sys_put_le16(uint16_t n, uint8_t *out) {
    out[0] = n;
    out[1] = n >> 8;
}
#include "src/hatsu_qi_trace.c"
int main(void) {
    uint8_t out[10];
    fail_pin = 25;
    assert(trace_init() < 0 && !inputs && !enabled);
    hatsu_qi_trace_read(out);
    assert(out[1] == FAILED);
    fail_pin = 0;
    assert(trace_init() == 0 && inputs == (BIT(4) | BIT(25)) && enabled == inputs);
    cycle = UINT32_MAX - 5;
    edge(port, &callback, enabled);
    cycle += 8;
    mock_levels = BIT(4);
    edge(port, &callback, BIT(4));
    hatsu_qi_trace_read(out);
    assert(out[0] == 'Q' && out[1] == 5 && out[2] == 2 && out[4] == 244 && out[6] == 1);
    cycle += 32768;
    mock_levels |= BIT(25);
    edge(port, &callback, BIT(25));
    hatsu_qi_trace_read(out);
    assert(out[1] == 7 && out[6] == 2 && out[8] == 255 && out[9] == 255);
    for (int i = 0; i < EVENT_LIMIT; i++)
        edge(port, &callback, BIT(4));
    assert(flags == NOISY && rescheduled == 1);
    release_inputs(NULL);
    assert(!inputs && !enabled);
}
