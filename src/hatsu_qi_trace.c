/* SPDX-License-Identifier: MIT */
#include <zephyr/drivers/gpio.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include "hatsu_qi_trace.h"

/* R1.00.26 charge manager inputs. No pull, output, or wake configuration. */
static const struct device *const port = DEVICE_DT_GET(DT_NODELABEL(gpio0));
static const uint8_t pins[] = {4, 25};
static struct gpio_callback callback;
static struct k_spinlock lock;
static struct trace_pin {
    uint32_t fell_at;
    uint16_t count, low_us;
    bool falling_seen;
} trace[2];

enum { RUNNING = BIT(2), FAILED = BIT(3), NOISY = BIT(4) };
static uint8_t flags;
#define EVENT_LIMIT 2048

static void release_inputs(struct k_work *work) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    flags &= ~RUNNING;
    k_spin_unlock(&lock, key);
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        gpio_pin_interrupt_configure(port, pins[i], GPIO_INT_DISABLE);
        gpio_pin_configure(port, pins[i], GPIO_DISCONNECTED);
    }
    gpio_remove_callback(port, &callback);
}
static K_WORK_DELAYABLE_DEFINE(expiry, release_inputs);

static void edge(const struct device *dev, struct gpio_callback *cb, gpio_port_pins_t changed) {
    uint32_t now = k_cycle_get_32();
    gpio_port_value_t levels;
    k_spinlock_key_t key = k_spin_lock(&lock);
    if (!(flags & RUNNING)) {
        k_spin_unlock(&lock, key);
        return;
    }
    if (gpio_port_get_raw(dev, &levels)) {
        flags = FAILED;
    } else {
        for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
            if (!(changed & BIT(pins[i])))
                continue;
            struct trace_pin *p = &trace[i];
            if (++p->count >= EVENT_LIMIT)
                flags = NOISY;
            bool low = !(levels & BIT(pins[i]));
            if (low) {
                p->fell_at = now;
            } else if (p->falling_seen) {
                uint64_t us = k_cyc_to_us_floor64(now - p->fell_at);
                p->low_us = MIN(us, UINT16_MAX);
            }
            p->falling_seen = low;
        }
    }
    bool stop = !(flags & RUNNING);
    k_spin_unlock(&lock, key);
    if (stop)
        k_work_reschedule(&expiry, K_NO_WAIT);
}

void hatsu_qi_trace_read(uint8_t out[HATSU_QI_TRACE_SIZE]) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    gpio_port_value_t levels;
    out[0] = 'Q';
    out[1] = flags;
    if (flags & RUNNING) {
        if (gpio_port_get_raw(port, &levels))
            out[1] = FAILED;
        else
            out[1] |= ((levels >> pins[0]) & 1) | (((levels >> pins[1]) & 1) << 1);
    }
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        sys_put_le16(trace[i].count, out + 2 + i * 4);
        sys_put_le16(trace[i].low_us, out + 4 + i * 4);
    }
    k_spin_unlock(&lock, key);
}

static int trace_init(void) {
    flags = FAILED;
    if (!device_is_ready(port))
        return -ENODEV;
    gpio_init_callback(&callback, edge, BIT(4) | BIT(25));
    int rc = gpio_add_callback(port, &callback);
    if (rc)
        return rc;
    for (size_t i = 0; i < ARRAY_SIZE(pins); i++) {
        rc = gpio_pin_configure(port, pins[i], GPIO_INPUT);
        if (!rc)
            rc = gpio_pin_interrupt_configure(port, pins[i], GPIO_INT_EDGE_BOTH);
        if (rc)
            break;
    }
    if (!rc)
        rc = k_work_schedule(&expiry, K_MINUTES(20));
    if (rc < 0) {
        release_inputs(NULL);
        return rc;
    }
    flags = RUNNING;
    return 0;
}
SYS_INIT(trace_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
