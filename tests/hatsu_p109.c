/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

#define CONFIG_HATSU_P109_TEST 1
struct device {
    int ready;
};
struct bt_conn;
struct bt_gatt_attr;
struct k_work;
struct k_timer;
struct sensor_value {
    int val1, val2;
};
struct k_spinlock {
    int taken;
};
typedef int k_spinlock_key_t;
static struct device dev = {1};
static struct {
    uint32_t OUT, IN, PIN_CNF[16];
} port;
static bool usb, armed, stall, lost_usb, stuck, no_charge, read_error;
static int queued, now, deadline, writes, fail_write, pulses, mock_mv;
static uint8_t regs[12];
#define NRF_P1 (&port)
#define BIT(n) (1u << (n))
#define GPIO_PIN_CNF_INPUT_Disconnect 1
#define GPIO_PIN_CNF_INPUT_Pos 1
#define GPIO_PIN_CNF_DRIVE_S0D1 6
#define GPIO_PIN_CNF_DRIVE_Pos 8
#define GPIO_PIN_CNF_DIR_Output 1
#define nrf_power_usbregstatus_vbusdet_get(p) usb
#define zmk_usb_is_hid_ready() usb
#define DEVICE_DT_GET(x) (&dev)
#define device_is_ready(d) ((d)->ready)
#define sensor_sample_fetch_chan(d, c) 0
#define sensor_channel_get(d, c, v)                                                                \
    (*(v) = (struct sensor_value){mock_mv / 1000, (mock_mv % 1000) * 1000}, 0)
#define k_spin_lock(l) ((l)->taken = 1)
#define k_spin_unlock(l, k) ((l)->taken -= k)
#define k_uptime_get() now
#define irq_lock() 0
#define irq_unlock(key) ((void)(key))
#define K_WORK_DEFINE(name, fn)
#define K_WORK_DELAYABLE_DEFINE(name, fn)
#define K_TIMER_DEFINE(name, fn, stop)
#define k_timer_start(t, ms, p)                                                                    \
    do {                                                                                           \
        deadline = now + (ms);                                                                     \
        armed = true;                                                                              \
    } while (0)
#define k_timer_stop(t) (armed = false)
#define K_MSEC(x) (x)
#define k_work_submit_to_queue(q, w) (++queued)
#define k_work_schedule_for_queue(q, w, t) ((void)0)
#define BT_GATT_SERVICE_DEFINE(...)
#define SYS_INIT(...)
#define BT_GATT_ERR(x) (-1)
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define BUILD_ASSERT(x) _Static_assert(x, #x)
static void sys_put_le16(uint16_t val, uint8_t *dst) {
    dst[0] = val;
    dst[1] = val >> 8;
}
static ssize_t bt_gatt_attr_read(struct bt_conn *c, const struct bt_gatt_attr *a, void *b,
                                 uint16_t n, uint16_t off, const void *value, uint16_t size) {
    assert(!off && n == size);
    memcpy(b, value, size);
    return size;
}
static void k_msleep(int ms);
static int i2c_reg_read_byte(const struct device *, uint16_t, uint8_t, uint8_t *);
static int i2c_reg_write_byte(const struct device *, uint16_t, uint8_t, uint8_t);
#include "src/hatsu_ble_voltage.c"

static void k_msleep(int ms) {
    if (port.PIN_CNF[9] == PIN_LOW) {
        assert(armed && !memcmp(regs, reduced, 8));
        pulses++;
        if (lost_usb)
            usb = false;
    }
    now += ms;
    if (armed && now >= deadline) {
        release_pin(NULL);
        armed = false;
    }
}

static int i2c_reg_read_byte(const struct device *d, uint16_t addr, uint8_t reg, uint8_t *v) {
    assert(d == &dev && addr == 0x6b && reg < sizeof(regs));
    if (port.PIN_CNF[9] == PIN_LOW) {
        if (read_error)
            return -1;
        if (stall) {
            k_msleep(2100);
            assert(pin_free());
        }
    }
    *v = regs[reg];
    if (reg == 8 && !no_charge && (port.PIN_CNF[9] == PIN_LOW || (stuck && pulses))) {
        *v |= 0x10;
    }
    return 0;
}

static int i2c_reg_write_byte(const struct device *d, uint16_t addr, uint8_t reg, uint8_t v) {
    assert(d == &dev && addr == 0x6b && pin_free());
    assert(reg == 0 || reg == 2 || reg == 3);
    assert(v == reduced[reg] || v == original[reg] || (reg == 2 && v == 0x80));
    if (v == original[reg])
        assert(!stuck && usb);
    if (++writes == fail_write)
        return -1;
    regs[reg] = v;
    return 0;
}

static void reset(void) {
    pulse = (struct pulse_result){0};
    faults = (struct fault_pair){0};
    queued = now = writes = pulses = fail_write = 0;
    mock_mv = 3261;
    usb = true;
    armed = stall = lost_usb = stuck = no_charge = read_error = false;
    port.PIN_CNF[9] = PIN_RELEASED;
    memcpy(regs, original, 8);
    regs[8] = 0x45;
    regs[9] = regs[10] = 0x80;
    regs[11] = 0x14;
}
#define START() start_pulse(NULL, NULL, "P109-2s", 7, 0, 0)
static void run(void) {
    assert(START() == 7 && START() < 0 && queued == 1);
    run_pulse(NULL);
    assert(!armed && START() < 0 && queued == 1);
    assert(port.PIN_CNF[9] != PIN_LOW);
}

int main(void) {
    reset();
    struct pulse_result result;
    assert(read_pulse(NULL, NULL, &result, sizeof(result), 0) == 20 && !result.state && !queued);
    assert(start_pulse(NULL, NULL, "invalid", 7, 0, 0) < 0);
    usb = false;
    assert(START() < 0);
    usb = true;
    now = 300001;
    assert(START() < 0);
    reset();
    faults.state = FAULT_OK;
    assert(START() < 0);
    reset();
    run();
    assert(pulse.state == PULSE_COMPLETE && pulse.active == 0x55 && pulse.after == 0x45);
    assert(pulse.samples == 20 && pulse.restored && !memcmp(regs, original, 8));
    reset();
    no_charge = true;
    run();
    assert(!pulse.active && pulse.restored);
    reset();
    mock_mv = 2700;
    run();
    assert(!writes && !pulses);
    reset();
    regs[11] = 0;
    run();
    assert(!writes && !pulses);
    reset();
    regs[9] = 0x86;
    run();
    assert(!writes && !pulses);
    reset();
    regs[8] = 0x55;
    run();
    assert(!writes && !pulses);
    reset();
    regs[5] = 0;
    run();
    assert(!writes && !pulses);
    reset();
    port.PIN_CNF[9] = 1;
    run();
    assert(!writes && !pulses && port.PIN_CNF[9] == 1);
    for (int i = 1; i <= 6; i++) {
        reset();
        fail_write = i;
        run();
        if (i <= 3)
            assert(!pulses && pulse.restored && pulse.state == PULSE_LIMIT_FAILED);
        else
            assert(pulse.state == PULSE_RESTORE_FAILED && !pulse.restored);
    }
    reset();
    stall = true;
    run();
    assert(pulse.state == PULSE_ABORTED && pulse.restored);
    reset();
    read_error = true;
    run();
    assert(pulse.state == PULSE_ABORTED && pulse.restored);
    reset();
    stuck = true;
    run();
    assert(pulse.state == PULSE_STOP_UNCONFIRMED && regs[2] == 0x80);
    reset();
    lost_usb = true;
    run();
    assert(pulse.state == PULSE_STOP_UNCONFIRMED && !pulse.restored);
}
