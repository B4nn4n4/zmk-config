/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/types.h>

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
    uint32_t OUTCLR, OUT, IN, PIN_CNF[16], LATCH;
} port, port0;
#ifdef CONFIG_HATSU_QI_WAKE
static struct {
    uint32_t GPREGRET2, RESETREAS;
} mock_power;
#define NRF_POWER (&mock_power)
#define POWER_RESETREAS_OFF_Msk (1u << 16)
#define GPIO_PIN_CNF_SENSE_Low 3
#define GPIO_PIN_CNF_SENSE_Pos 16
#define CONFIG_ZMK_IDLE_SLEEP_TIMEOUT 3600000
static int powered_off;
static void sys_poweroff(void) { powered_off++; }
static void sys_put_le32(uint32_t value, uint8_t *dest) { memcpy(dest, &value, 4); }
#endif
#define NRF_P0 (&port0)
static int activity;
#define ZMK_ACTIVITY_IDLE 1
#define ZMK_ACTIVITY_SLEEP 2
#define zmk_activity_get_state() activity
static bool usb, armed, suspended, stuck, no_charge, read_error;
static int fault_reads, fault_error_at;
static uint8_t next_fault;
static bool fetch_error, get_error, gauge_error_after_fault;
static int now, deadline, writes, fail_write, mock_mv, last_kick;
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
#define sensor_sample_fetch_chan(d, c) (fetch_error ? -1 : 0)
#define sensor_channel_get(d, c, v)                                                                \
    (get_error ? -1 : (*(v) = (struct sensor_value){mock_mv / 1000, (mock_mv % 1000) * 1000}, 0))
#define k_spin_lock(l) ((l)->taken = 1)
#define k_spin_unlock(l, k) ((l)->taken -= k)
static int64_t k_uptime_get(void) { return now; }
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
#define K_NO_WAIT 0
#define K_MSEC(x) (x)
#define k_work_submit_to_queue(q, w) (++queued)
#define k_work_schedule_for_queue(q, w, t) ((void)(t))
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
#define CONFIG_USB_MAX_POWER 250
#define CONFIG_ZMK_LOW_PRIORITY_THREAD_STACK_SIZE 2048
#define CONFIG_BOARD_HATSU_LEFT_NRF52840_ZMK 1
#ifndef CONFIG_HATSU_USB_AUTO_CHARGE
#define CONFIG_HATSU_USB_AUTO_CHARGE 0
#endif
#define IS_ENABLED(x) (x)
#define GPIO_PIN_CNF_PULL_Pullup 3
#define GPIO_PIN_CNF_PULL_Pos 2
#define USB_DC_SUSPEND 1
#define zmk_usb_get_status() suspended
#define ZMK_EVENT_IMPL(x)
#define ZMK_SUBSCRIPTION(...)
#define ZMK_LISTENER(...)
#define ZMK_EV_EVENT_BUBBLE 0
#define BT_CONN_CB_DEFINE(name)                                                                    \
    struct {                                                                                       \
        void (*disconnected)(struct bt_conn *, uint8_t);                                           \
    } name
typedef int zmk_event_t;
#define ZMK_EVENT_DECLARE(x)
#define raise_hatsu_charge_changed(x) ((void)(x))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define sys_get_le16(b) ((b)[0] + 256 * (b)[1])
#include "hatsu_charge_limit_stubs.h"
static int i2c_reg_read_byte(const struct device *, uint16_t, uint8_t, uint8_t *);
static int i2c_reg_write_byte(const struct device *, uint16_t, uint8_t, uint8_t);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
#define CONFIG_ZMK_BATTERY_REPORTING_FETCH_MODE_LITHIUM_VOLTAGE 1
#include "src/hatsu_charge_limit.c"
#endif
#include "src/hatsu_charger.c"

static bool lift_after_power_read;
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
static bool last_published_qi;
#endif
static int stop_during_reg = -1;
static int preflight_mv;
static int i2c_reg_read_byte(const struct device *d, uint16_t addr, uint8_t reg, uint8_t *v) {
    assert(d == &dev && addr == 0x6b && reg < 12);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    /* A reader during pad removal must still see the last complete poll. */
    if (updating)
        assert(hatsu_charge_is_qi() == last_published_qi);
#endif
    if (reg == stop_during_reg) {
        stop_during_reg = -1;
        assert(write_control(NULL, NULL, "stop", 4, 0, 0) == 4);
        assert(port.PIN_CNF[PIN] == PULL_UP);
        port.IN = BIT(PIN);
    }
    if (read_error && (reg == 2 || reg == 10))
        return -1;
    *v = regs[reg];
    if (reg == 10 && lift_after_power_read) {
        lift_after_power_read = false;
        regs[8] = 1;
        regs[10] = 0;
        no_charge = true;
    }
    if (reg == 9) {
        if (preflight_mv) {
            mock_mv = preflight_mv;
            preflight_mv = 0;
        }
        if (gauge_error_after_fault)
            fetch_error = true;
        if (++fault_reads == fault_error_at)
            return -1;
        regs[reg] = next_fault;
        next_fault = 0;
    }
    if (reg == 8 && !no_charge && (regs[1] & CHARGE_ENABLE) &&
        (port.PIN_CNF[PIN] == SINK_LOW || stuck))
        *v |= 0x10;
    return 0;
}
static int i2c_reg_write_byte(const struct device *d, uint16_t addr, uint8_t reg, uint8_t v) {
    assert(d == &dev && addr == 0x6b && reg <= 3);
    if (port.PIN_CNF[PIN] == SINK_LOW)
        assert(armed && reg == 1 && v == (ENABLE | WATCHDOG_RESET));
    if (++writes == fail_write)
        return -1;
    if (reg == 1 && (v & WATCHDOG_RESET)) {
        last_kick = now;
        v &= ~WATCHDOG_RESET;
    }
    regs[reg] = v;
    return 0;
}
static void step(int ms) {
    now += ms;
    if (armed && now >= deadline) {
        armed = false;
        expire(NULL);
    }
    port.IN = port.PIN_CNF[PIN] == PULL_UP ? BIT(PIN) : 0;
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    last_published_qi = hatsu_charge_is_qi();
#endif
    poll_charge(NULL);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    assert(hatsu_charge_is_qi() == (hatsu_charge_active() && qi_selected()));
#endif
    if (port.PIN_CNF[PIN] == SINK_LOW) {
        assert(armed &&
               (qi_selected() ? !usb && !(port0.IN & BIT(5)) && activity != ZMK_ACTIVITY_SLEEP
                              : usb && !suspended));
        assert(regs[1] == ENABLE && regs[3] == 0 && regs[5] == 0x9f);
        assert(now - last_kick < 40000);
        assert(regs[2] == (live.mode == PROBING ? CHECK : FAST));
    }
}
#define CMD(s) write_control(NULL, NULL, s, sizeof(s) - 1, 0, 0)
static void reset(void) {
    port0.IN = activity = 0;
#ifdef CONFIG_HATSU_QI_WAKE
    mock_power.RESETREAS = mock_power.GPREGRET2 = port0.LATCH = wake_accepted = 0;
    capture_wake();
#ifdef CONFIG_HATSU_QI_WAKE_TEST
    test_until = 0;
#endif
#endif
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    qi_awake_until = 0;
#endif
#ifdef HATSU_HAS_QI
    qi_session = 0;
    battery_samples_needed = 0;
#endif
    usb = true;
    suspended = armed = stuck = no_charge = read_error = false;
    fetch_error = get_error = gauge_error_after_fault = false;
    fault_error_at = next_fault = preflight_mv = 0;
    now = deadline = fault_reads = writes = fail_write = expired = request = session_active =
        charging = display = entered = next_kick = 0;
    reached_high = limit_stopped = false;
    fault_capture = CAPTURE_ABSENT;
    live = published = (struct status){0};
    mock_mv = 3261;
    memcpy(regs,
           (uint8_t[]){0x17, 0x1a, 0xa2, 0x22, 0x58, 0x9f, 0x66, 0x4c, 0x45, 0x80, 0x80, 0x14}, 12);
    init_gate();
    step(500);
    step(500);
    assert(live.mode == (automatic ? REPLUG : IDLE) && regs[1] == INHIBIT && !armed);
    assert(CMD("qi-test") < 0);
}
static void probe(void) {
    assert(CMD("verify") == 6 && CMD("verify") < 0);
    step(500);
    assert(armed && live.mode == PROBING);
    for (int i = 0; i < 4; i++)
        step(250);
    assert(!armed && live.mode == VERIFYING && live.probe_phase == 0x55);
}
static void start(void) {
    probe();
    for (int i = 0; i < 110; i++)
        step(500);
    assert(live.mode == READY && regs[1] == INHIBIT && !armed);
    assert(CMD("charge") == 6);
    step(500);
    step(500);
    assert(live.mode == CHARGING && hatsu_charge_active() && armed);
}
static void unplug(void) {
    usb = false;
    regs[8] = 1;
    regs[10] = 0;
    if (!qi_selected()) {
        usb_event(NULL);
        assert(port.PIN_CNF[PIN] == PULL_UP);
    }
    step(500);
    assert(port.PIN_CNF[PIN] == PULL_UP);
    step(1000);
}
static void plug(void) {
    usb = true;
    regs[8] = 0x45;
    regs[10] = 0x80;
    step(500);
}
static void auto_probe(void) {
    unplug();
    assert(live.mode == ARMED && !armed);
    suspended = true;
    plug();
    assert(!armed && live.mode == ARMED);
    suspended = false;
    step(500);
    assert(live.mode == SETTLING && !armed);
    step(1500);
    assert(live.mode == SETTLING && !armed);
    step(500);
    assert(live.mode == PROBING && armed);
    step(1000);
    assert(live.mode == VERIFYING && !armed);
}
static void auto_start(void) {
    auto_probe();
    assert(CMD("verify") < 0 && CMD("charge") < 0);
    for (int i = 0; i < 110; i++)
        step(500);
    assert(live.mode == READY && !armed && regs[1] == INHIBIT);
    step(500);
    step(500);
    assert(live.mode == CHARGING && armed && hatsu_charge_active());
}

static void prepare_start(bool full) {
    if (automatic) {
        if (full)
            auto_probe();
        else {
            unplug();
            plug();
            assert(live.mode == SETTLING);
        }
    } else if (full) {
        probe();
    }
    if (full) {
        step(55000);
        assert(live.mode == READY);
    }
    if (!automatic)
        assert((full ? CMD("charge") : CMD("verify")) == 6);
}

static void test_start_voltage(void) {
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    saved = LIMIT_OFF;
#endif
    int threshold = automatic ? 4108 : 4208;
    for (int full = 0; full <= 1; full++) {
        for (int final = 0; final <= 1; final++) {
            reset();
            prepare_start(full);
            int reads = fault_reads;
            mock_mv = threshold - final;
            if (final)
                preflight_mv = threshold;
            step(automatic && !full ? 2000 : 500);
            assert(!armed && port.PIN_CNF[PIN] == PULL_UP && regs[1] == INHIBIT && regs[0] == 0);
            assert(sys_get_le16(live.mv) == threshold && live.valid);
            assert(fault_reads == reads + 2 * final);
            assert(automatic ? live.mode == STOPPING && !limit_stopped
                             : live.mode == LOCKED && live.reason == CELL);
        }
    }
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    saved = LIMIT_DEFAULT;
#endif
}

static void test_gauge_errors(void) {
    for (int i = 0; i < 3; i++) {
        reset();
        if (i < 2) {
            if (automatic)
                auto_start();
            else
                start();
            fetch_error = i == 0;
            get_error = i == 1;
        } else {
            prepare_start(false);
            gauge_error_after_fault = true;
        }
        step(i == 2 && automatic ? 2000 : 500);
        assert(!armed && regs[1] == INHIBIT && live.mode == LOCKED && live.reason == IO);
        assert(!published.valid && !sys_get_le16(published.mv));
        regs[1] = ENABLE;
        step(500);
        assert(!armed && regs[1] == INHIBIT && !published.valid);
    }
}

static void test_fault_capture(void) {
    for (int count = 1; count <= 3; count++) {
        reset();
        uint8_t frame[22];
        size_t size = sizeof(struct status) + (auto_qi ? 2 : 0);
#if defined(CONFIG_HATSU_QI_TEST) && !defined(CONFIG_HATSU_QI_AUTO_CHARGE)
        size++;
#endif
        assert(read_control(NULL, NULL, frame, size, 0) == size);
        assert(frame[13] == CAPTURE_ABSENT && !fault_reads);
        prepare_start(true);
        int reads = fault_reads;
        assert(fault_capture == CAPTURE_PAIR && reads == 2);
        /* Preflight accepts a past input transient and a cleared watchdog bit. */
        regs[9] = 0x10;
        next_fault = 0x80;
        step(500);
        assert(live.mode == CHARGING && fault_reads == reads + 2);
        assert(live.history == 0x10 && live.fault == 0x80);
        regs[9] = 0x20;
        next_fault = 0x04;
        if (count < 3)
            fault_error_at = fault_reads + count;
        no_charge = true;
        step(1000);
        assert(live.mode == LOCKED && live.reason == PHASE_ERROR && !armed);
        assert(read_control(NULL, NULL, frame, size, 0) == size);
        assert(frame[11] == (count == 1 ? 0 : 0x20));
        assert(frame[12] == (count == 3 ? 0x04 : 0));
        const uint8_t captures[] = {CAPTURE_ABSENT, CAPTURE_HISTORY, CAPTURE_PAIR};
        assert(frame[13] == (live.probe_phase | captures[count - 1]));
        assert(fault_reads == reads + 2 + (count == 1 ? 1 : 2));
    }
}

static void test_auto(void) {
    /* A stop during USB sampling can change phase after the pin was read. */
    reset();
    auto_start();
    stop_during_reg = 0x0b;
    step(500);
    assert(!armed && live.mode == STOPPING && regs[1] == INHIBIT);
    step(55000);
    assert(live.mode == DONE);
    auto_start();

    /* A stop can also arrive during the probe's final preflight. */
    reset();
    unplug();
    plug();
    stop_during_reg = 9;
    step(2000);
    assert(!armed && live.mode == STOPPING && regs[1] == INHIBIT);

    reset();
    step(60000);
    assert(live.mode == REPLUG && !armed && CMD("verify") < 0);
    auto_start();
    disconnected(NULL, 0);
    int reads = fault_reads;
    for (int i = 0; i < 180; i++)
        step(500);
    assert(fault_reads == reads && armed && live.mode == CHARGING && now - last_kick < 8000);
    assert(CMD("stop") == 4 && port.PIN_CNF[PIN] == PULL_UP);
    step(500);
    step(56000);
    assert(live.mode == DONE && !armed && regs[1] == INHIBIT);
    suspended = true;
    usb_event(NULL);
    step(500);
    suspended = false;
    step(500);
    step(60000);
    assert(live.mode == REPLUG && !armed);
    auto_start();
    suspended = true;
    usb_event(NULL);
    assert(port.PIN_CNF[PIN] == PULL_UP);
    step(500);
    suspended = false;
    step(500);
    step(60000);
    assert(live.mode == REPLUG && !armed);
    auto_start();
    unplug();
    assert(!armed && live.mode == ARMED);
    plug();
    assert(CMD("stop") == 4);
    step(500);
    step(60000);
    assert(live.mode == DONE && !armed);
    reset();
    auto_probe();
    stuck = true;
    step(1200);
    assert(live.mode == LOCKED && !armed);
    unplug();
    plug();
    assert(live.mode == LOCKED && !armed);
    reset();
    auto_probe();
    regs[9] = 0x20;
    step(55000);
    step(500);
    assert(live.mode == LOCKED && live.reason == FAULT && !armed);
    reset();
    auto_start();
    step(2600);
    assert(live.mode == LOCKED && !armed && live.reason == STALLED);
    reset();
    auto_start();
    regs[8] = 0x5d;
    step(500);
    assert(!armed && live.mode == STOPPING);
    reset();
    auto_start();
    entered = now - SESSION_MS;
    step(500);
    assert(!armed && live.reason == TIMEOUT);
    for (int i = 0; i < 4; i++) {
        reset();
        mock_mv = (int[]){0, 2800, 4108, 4300}[i];
        unplug();
        assert(live.mode == NO_USB);
        plug();
        step(61000);
        assert(!armed && live.mode == REPLUG);
    }
    reset();
    usb = false; /* Charger sees input but nRF does not see wired VBUS. */
    step(500);
    step(1000);
    assert(live.mode == NO_USB && !armed);
    reset();
    unplug();
    plug();
    mock_mv = 0;
    step(2000);
    assert(live.mode == LOCKED && live.reason == CELL && !armed);
}
#ifdef HATSU_HAS_QI
static void pad(void) {
    reset();
    unplug();
    assert(CMD("qi-test") < 0);
    regs[8] = 0x45;
    regs[10] = 0x80;
    port0.IN = BIT(USB_SENSE);
    step(1000);
    assert(!qi_selected() && CMD("qi-test") < 0);
    port0.IN = 0;
    step(1000);
    assert(live.mode == (auto_qi ? SETTLING : QI_PRESENT) && qi_selected() && !armed);
    if (!auto_qi)
        step(60000);
    uint8_t response[22];
    assert(read_control(NULL, NULL, response, auto_qi ? 22 : 21, 0) == (auto_qi ? 22 : 21));
    assert(response[20] == (auto_qi ? 0x9c : 4));
    assert(!armed && CMD("verify") < 0 && CMD("charge") < 0);
    if (auto_qi)
        assert(CMD("qi-test") < 0);
    else
        assert(CMD("qi-test") == 7 && CMD("qi-test") < 0);
}
static void qi_start(void) {
    pad();
    step(500);
    assert(live.mode == SETTLING && !armed);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    /* Show Qi startup before the charger reports an active phase to BLE. */
    assert(hatsu_charge_display_get() == HATSU_QI_PULSE);
    assert(!hatsu_charge_active() && !hatsu_charge_is_qi());
#endif
    step(2000);
    assert(live.mode == PROBING && armed);
    step(1000);
    assert(live.mode == VERIFYING && !armed);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    assert(hatsu_qi_keep_awake());
    assert(hatsu_charge_display_get() == HATSU_QI_PULSE);
#endif
    for (int i = 0; i < 110; i++)
        step(500);
    assert(live.mode == READY && !armed);
    step(500);
    step(500);
    assert(live.mode == CHARGING && armed && hatsu_charge_active());
}
static void test_qi(void) {
    /* The receiver check runs before the pin sample. */
    qi_start();
    stop_during_reg = 10;
    step(500);
    assert(!armed && live.mode == STOPPING && regs[1] == INHIBIT);

    pad();
    disconnected(NULL, 0);
    step(500);
    assert(live.mode == (auto_qi ? SETTLING : STOPPING) && !armed);
    qi_start();
    int reads = fault_reads;
    for (int i = 0; i < 240; i++)
        step(500);
    if (auto_qi) {
        assert(armed && live.mode == CHARGING && CMD("stop") == 4);
        step(500);
    }
    assert(!armed && live.mode == STOPPING && regs[1] == INHIBIT && regs[0] == 0);
    assert(fault_reads == reads);
    step(56000);
    assert(live.mode == DONE && CMD("qi-test") < 0 && !hatsu_charge_active());
    assert(hatsu_charge_display_get() == HATSU_POWERED);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    step(2500);
    assert(!hatsu_qi_keep_awake());
#endif
    unplug();
    if (auto_qi) {
        assert(live.mode == NO_USB && !armed);
        regs[8] = 0x44;
        regs[10] = 0x80;
        step(1000);
        step(60000);
        assert(live.mode == NO_USB && !armed);
        unplug();
        step(1000);
        step(1000);
    }
    assert(live.mode == ARMED && !qi_selected());
    qi_start();
    disconnected(NULL, 0);
    step(500);
    if (auto_qi) {
        assert(armed && live.mode == CHARGING);
        read_error = true;
        step(500);
        assert(!armed && live.mode == LOCKED && live.reason == IO);
    } else {
        assert(port.PIN_CNF[PIN] == PULL_UP && !armed && live.mode == STOPPING);
    }
    qi_start();
    unplug();
    if (auto_qi) {
        step(1000);
        step(1000);
        /* First removal tick sampled the pin before the simulated pull-up. */
        assert(live.mode == NO_USB && !armed);
        step(1000);
    }
    assert(!armed && live.mode == ARMED && !hatsu_charge_active());
    qi_start();
    usb = true;
    usb_event(NULL);
    assert(port.PIN_CNF[PIN] == PULL_UP);
    step(500);
    step(500);
    assert(!armed && !qi_selected() && live.mode == REPLUG);
    qi_start();
    activity = ZMK_ACTIVITY_SLEEP;
    usb_event(NULL);
    assert(port.PIN_CNF[PIN] == PULL_UP);
    step(500);
    assert(!armed && !qi_selected());
    qi_start();
    port0.IN = BIT(USB_SENSE);
    step(500);
    assert(!armed && !qi_selected() && regs[1] == INHIBIT);
    qi_start();
    step(3000);
    assert(!armed && live.mode == LOCKED);
    if (auto_qi) {
        pad();
        regs[9] = 0x20;
        step(2000);
        assert(!armed && live.mode == LOCKED && live.reason == FAULT);
        qi_start();
        entered = now - SESSION_MS;
        step(500);
        assert(!armed && live.mode == LOCKED && live.reason == TIMEOUT);
        qi_start();
        mock_mv = 4120;
        regs[8] = 0x5d;
        step(500);
        assert(!armed && live.mode == STOPPING);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
        enum hatsu_charge_display full = firmware_default ? HATSU_POWERED : HATSU_CHARGE_GREEN;
        assert(hatsu_charge_display_get() == full);
        regs[8] = 0x45;
        step(56000);
        assert(live.mode == DONE && hatsu_charge_display_get() == full);
        assert(hatsu_qi_keep_awake() == !firmware_default);
#endif
        unplug();
        assert(hatsu_charge_display_get() == HATSU_ON_BATTERY);
    }
}
#endif
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
static void test_qi_removal(void) {
    /* A reset on a powered pad is not a qualified wake. Brief receiver
     * dropouts must not turn it into a fresh placement. */
    reset();
    transition(NO_USB);
    usb = false;
    step(1000);
    for (int samples = 1; samples <= 4; samples++) {
        regs[8] = 1;
        regs[10] = 0;
        for (int i = 0; i < samples; i++)
            step(1000);
        regs[8] = 0x45;
        regs[10] = 0x80;
        step(1000);
        step(2000);
        if (samples < 4)
            assert(live.mode == NO_USB && !armed);
        else
            assert(live.mode == PROBING && armed);
    }

    /* PG drops before VBUS_GD or voltage limiting starts as the pad is lifted. */
    for (int i = 0; i < 3; i++) {
        qi_start();
        int reads = fault_reads;
        if (i == 2)
            lift_after_power_read = true;
        else if (i)
            regs[10] |= BIT(6);
        else
            regs[8] &= ~BIT(2);
        step(500);
        assert(!armed && live.mode == QI_LOSS && regs[1] == INHIBIT && regs[0] == 0);
        assert(fault_reads == reads + 2);
        unplug();
        assert(!qi_selected() && live.mode == NO_USB);
        step(1000);
        assert(live.mode == NO_USB);
        step(1000);
        assert(live.mode == ARMED && !armed && !hatsu_qi_keep_awake());
    }
    for (int i = 0; i < 10; i++) {
        qi_start();
        regs[10] |= BIT(6);
        if (i == 0)
            regs[9] = 0x20;
        if (i == 1)
            regs[8] |= BIT(1);
        if (i == 2)
            regs[10] |= BIT(2);
        if (i == 3)
            mock_mv = 3099;
        if (i == 4)
            regs[2] = 0xa2;
        step(500);
        assert(!armed && regs[1] == INHIBIT);
        if (i < 5) {
            assert(live.mode == LOCKED);
        } else {
            assert(live.mode == QI_LOSS);
            regs[8] = 1;
            regs[10] = 0;
            if (i == 5)
                regs[10] = 0x80;
            if (i == 6)
                regs[8] = 0x45;
            if (i == 7)
                read_error = true;
            if (i == 8)
                regs[1] = ENABLE;
            step(i == 9 ? 1500 : 500);
            assert(!armed && live.mode == LOCKED);
        }
        unplug();
        assert(live.mode == LOCKED && !armed);
    }
}

static void test_limit(void) {
    reset();
    assert(hatsu_limit_enabled() == firmware_default);
    assert(CMD("limit:\x03") < 0 && CMD("limit:") < 0);
    assert(CMD("limit:\x01") == 7 && CMD("limit:\x02") < 0);
    assert(hatsu_limit_status() & BIT(4));
    save_limit(NULL);
    assert(hatsu_limit_enabled() && !(hatsu_limit_status() & BIT(4)));
    saved = LIMIT_DEFAULT;
    assert(load_limit("limit80", 1, read_policy, NULL) == 0 && saved == LIMIT_ON);
    save_error = -1;
    assert(CMD("limit:\x02") == 7);
    save_limit(NULL);
    assert(hatsu_limit_enabled() && (hatsu_limit_status() & BIT(5)));
    save_error = 0;
    queue_error = -1;
    assert(CMD("limit:\x02") < 0 && !pending);
    queue_error = 0;
    assert(charge_percent(4042) == 79 && charge_percent(4043) == 80);
    for (int mv = 4042; mv <= 4043; mv++) {
        for (int phase_fault = 0; phase_fault <= 1; phase_fault++) {
            reset();
            auto_start();
            mock_mv = mv;
            int reads = fault_reads;
            int kick = last_kick;
            next_kick = 0;
            if (phase_fault) {
                no_charge = true;
                regs[9] = 0x20;
            } else {
                regs[2] = 0xa2;
            }
            step(500);
            assert(!armed && !limit_stopped && live.mode == LOCKED && regs[1] == INHIBIT);
            assert(last_kick == kick);
            assert(live.reason == (phase_fault ? PHASE_ERROR : CONFIG_ERROR));
            assert(fault_reads == reads + 2 * phase_fault);
            if (phase_fault)
                assert(live.history == 0x20);
            unplug();
            plug();
            step(2000);
            assert(live.mode == LOCKED && !armed);
        }
    }
    /* The final sample can cross the cutoff after the poll's first reading. */
    for (int probe = 0; probe <= 1; probe++) {
        reset();
        if (probe) {
            unplug();
            plug();
        } else {
            auto_probe();
            step(55000);
            assert(live.mode == READY);
        }
        mock_mv = 4042;
        preflight_mv = 4043;
        step(probe ? 2000 : 500);
        assert(!armed && live.mode == STOPPING && regs[1] == INHIBIT && limit_stopped);
        assert(hatsu_charge_display_get() == HATSU_POWERED);
        mock_mv = 3900;
        step(55000);
        assert(!armed && live.mode == DONE);
    }
    for (int use_qi = 0; use_qi <= 1; use_qi++) {
        reset();
        if (use_qi)
            qi_start();
        else
            auto_start();
        mock_mv = 4042;
        step(500);
        assert(armed);
        assert(hatsu_charge_display_get() == (use_qi ? HATSU_QI_PULSE : HATSU_CHARGE_PULSE));
        assert(hatsu_charge_is_qi() == !!use_qi);
        mock_mv = 4043;
        int kick = last_kick;
        next_kick = 0;
        step(500);
        assert(!armed && live.mode == STOPPING && regs[1] == INHIBIT && limit_stopped);
        assert(last_kick == kick);
        assert(hatsu_charge_display_get() == HATSU_POWERED);
        mock_mv = 3880;
        for (int i = 0; i < 109; i++) {
            step(500);
            assert(live.mode == STOPPING && hatsu_qi_keep_awake() == !!use_qi);
        }
        step(500);
        step(2500);
        assert(live.mode == DONE && hatsu_charge_display_get() == HATSU_POWERED);
        assert(!hatsu_charge_active() && !hatsu_qi_keep_awake());
        uint8_t response[22];
        assert(read_control(NULL, NULL, response, sizeof(response), 0) == 22);
        assert((response[21] & BIT(6)) && !(response[20] & (BIT(6) | BIT(4))));
        unplug();
        assert(!hatsu_charge_is_qi());
        assert(!limit_stopped && hatsu_charge_display_get() == HATSU_ON_BATTERY);
    }
    reset();
    unplug();
    mock_mv = 4050;
    plug();
    assert(!armed && live.mode == STOPPING && !fault_reads);
    assert(CMD("limit:\x02") == 7);
    save_limit(NULL);
    step(56000);
    assert(!armed && live.mode == DONE && !hatsu_limit_enabled());
    for (int full = 0; full <= 1; full++) {
        reset();
        prepare_start(full);
        mock_mv = 4042;
        preflight_mv = 4043;
        step(full ? 500 : 2000);
        assert(armed && live.mode == (full ? CHARGING : PROBING));
        assert(hatsu_charge_display_get() == HATSU_CHARGE_GREEN);
        mock_mv = 4000;
        step(500);
        assert(hatsu_charge_display_get() == HATSU_CHARGE_GREEN);
    }
    qi_start();
    mock_mv = 4050;
    step(500);
    assert(armed && hatsu_charge_active() && hatsu_charge_display_get() == HATSU_CHARGE_GREEN);
    assert(CMD("limit:\x00") == 7);
    save_limit(NULL);
    assert(hatsu_limit_enabled() == firmware_default && flash_policy == LIMIT_DEFAULT);
    reset();
    mock_mv = 4130;
    unplug();
    regs[8] = 0x44;
    regs[10] = 0x80;
    step(1000);
    assert(!armed &&
           hatsu_charge_display_get() == (firmware_default ? HATSU_POWERED : HATSU_CHARGE_GREEN));
    step(56000);
    assert(!armed && hatsu_qi_keep_awake() == !firmware_default);
}

static bool zmk_usb_is_powered(void) { return usb; }
#include "src/hatsu_qi_activity.h"

#ifdef CONFIG_HATSU_QI_WAKE
static void test_sleep_arm(void) {
    reset();
    assert(CMD("sleep-test") < 0);
    unplug();
    port0.IN = BIT(QI_IRQ_PIN);
    assert(can_arm_wake());
#ifdef CONFIG_HATSU_QI_WAKE_TEST
    assert(CMD("sleep-test") == 10 && CMD("sleep-test") < 0);
    assert(CONFIG_ZMK_IDLE_SLEEP_TIMEOUT == 30000);
    step(90000);
    assert(CONFIG_ZMK_IDLE_SLEEP_TIMEOUT == 3600000);
#else
    assert(CMD("sleep-test") < 0);
#endif
    port0.IN = 0;
    hatsu_qi_prepare_sleep();
    assert(!mock_power.GPREGRET2 && !port0.PIN_CNF[4]);
    port0.IN = BIT(4);
    mock_power.GPREGRET2 = 9;
    hatsu_qi_prepare_sleep();
    assert(mock_power.GPREGRET2 == 9 && !port0.PIN_CNF[4]);
    mock_power.GPREGRET2 = 0;
    now += 1600;
    assert(!can_arm_wake());
    step(0);
    activity = ZMK_ACTIVITY_SLEEP;
    sys_poweroff();
    assert(powered_off && mock_power.GPREGRET2 == QI_SLEEP_MARK);
    assert(port0.PIN_CNF[4] == 0x30000 && port.PIN_CNF[PIN] == PULL_UP);
}

static void test_wake_sources(void) {
    for (int i = 0; i < 14; i++) {
        reset();
        transition(NO_USB);
        usb = false;
        port0.IN = BIT(4);
        mock_power.GPREGRET2 = QI_SLEEP_MARK;
        mock_power.RESETREAS = POWER_RESETREAS_OFF_Msk;
        port0.LATCH = BIT(4);
        switch (i) {
        case 0:
            mock_power.GPREGRET2 = 0;
            break;
        case 1:
            mock_power.RESETREAS = 0;
            break;
        case 2:
            mock_power.RESETREAS |= BIT(2);
            break;
        case 3:
            port0.LATCH = BIT(2);
            break;
        case 4:
            usb = true;
            break;
        case 5:
            port0.IN |= BIT(5);
            break;
        case 6:
            regs[10] = 0xc0;
            break;
        case 7:
            mock_mv = 3099;
            break;
        case 8:
            mock_mv = 4108;
            break;
        case 9:
            now = 5000;
            break;
        case 10:
            read_error = true;
            break;
        case 11:
            port0.IN = 0;
            break;
        case 12:
            break;
        case 13:
            /* The pad can pulse P0.04 before the receiver has steady power. */
            regs[8] = 1;
            regs[10] = 0;
            break;
        }
        capture_wake();
        assert(!mock_power.GPREGRET2);
        step(0);
        assert(!wake_pending && !armed);
        if (i < 12) {
            assert(!wake_accepted && !session_active);
            continue;
        }
        if (i == 13) {
            assert(live.mode == ARMED && !wake_accepted && !qi_selected());
            for (int j = 0; j < 8; j++)
                step(1000);
            assert(can_arm_wake() && !session_active && !armed);
            regs[8] = 0x44;
            regs[10] = 0x80;
            step(1000);
        }
        uint8_t report[10];
        hatsu_qi_wake_report(report);
        assert(report[0] == 'W' && (report[1] & 15) == (i == 12 ? 15 : 11));
        assert(live.mode == SETTLING && qi_selected() && !fault_reads);
        step(2000);
        assert(live.mode == PROBING && armed && fault_reads == 2);
        step(1000);
        assert(live.mode == VERIFYING && !armed);
        for (int j = 0; j < 110; j++)
            step(500);
        assert(live.mode == READY && !armed);
        step(500);
        assert(live.mode == CHARGING && armed);
        unplug();
    }
}
#endif

static void test_idle_power(void) {
    reset();
    assert(zmk_usb_is_powered() && !hatsu_qi_keep_awake());
    unplug();
    assert(!zmk_usb_is_powered());
    qi_start();
    activity = ZMK_ACTIVITY_IDLE;
    usb_event(NULL);
    int reads = fault_reads;
    for (int i = 0; i < 7205; i++) {
        step(500);
        assert(zmk_usb_is_powered() && !usb && live.mode == CHARGING && armed);
    }
    assert(fault_reads == reads);
    uint8_t response[22];
    assert(read_control(NULL, NULL, response, auto_qi ? 22 : 21, 0) == (auto_qi ? 22 : 21) &&
           response[20] == 0xbc);
    unplug();
#ifdef CONFIG_HATSU_QI_WAKE
    step(1000);
    step(1000);
    step(1000);
    assert(live.mode == ARMED);
#else
    step(2500);
#endif
    assert(!zmk_usb_is_powered() && !armed);
    qi_start();
    now += 2500; /* A stuck workqueue cannot defer sleep forever. */
    assert(!zmk_usb_is_powered());
    step(0);
    assert(!armed && live.mode == LOCKED && !zmk_usb_is_powered());
    qi_start();
    assert(CMD("limit:\x01") == 7);
    save_limit(NULL);
    mock_mv = 4043;
    step(500);
    assert(!armed && zmk_usb_is_powered());
    step(56000);
    step(2500);
    assert(live.mode == DONE && !zmk_usb_is_powered());
    assert(CMD("limit:\x00") == 7);
    save_limit(NULL);
}
#endif

int main(void) {
    test_start_voltage();
    test_gauge_errors();
    test_fault_capture();
    if (automatic) {
        test_auto();
#ifdef HATSU_HAS_QI
        test_qi();
#endif
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
#ifdef CONFIG_HATSU_QI_WAKE
        test_sleep_arm();
        test_wake_sources();
#endif
        test_qi_removal();
        test_idle_power();
        test_limit();
#endif
        return 0;
    }
    reset();
    assert(CMD("charge") < 0 && CMD("other") < 0);
    assert(write_control(NULL, NULL, "verify", 6, 1, 0) < 0);
    assert(write_control(NULL, NULL, "verify", 6, 0, 1) < 0);
    start();
    for (int i = 0; i < 140; i++)
        step(500);
    assert(live.mode == CHARGING && now - last_kick < 8000);
    assert(CMD("stop") == 4 && port.PIN_CNF[PIN] == PULL_UP);
    step(500);
    assert(regs[1] == INHIBIT && regs[0] == 0 && !armed);
    for (int i = 0; i < 110; i++) {
        if (i == 80) {
            regs[1] = ENABLE;
            regs[2] = 0xa2;
        }
        step(500);
        assert(regs[1] == INHIBIT && !armed);
    }
    assert(live.mode == DONE && !hatsu_charge_active());
    reset();
    probe();
    stuck = true;
    step(1000);
    assert(live.mode == LOCKED && live.reason == PHASE_ERROR && regs[1] == INHIBIT);
    reset();
    start();
    step(2600);
    assert(live.reason == STALLED && !armed);
    reset();
    start();
    disconnected(NULL, 0);
    step(500);
    assert(!armed && regs[1] == INHIBIT);
    reset();
    start();
    suspended = true;
    usb_event(NULL);
    step(500);
    assert(!armed && live.mode == NO_USB);
    suspended = false;
    step(500);
    assert(live.mode == IDLE);
    reset();
    start();
    usb = false;
    step(500);
    usb = true;
    step(500);
    assert(!armed && live.mode == IDLE && CMD("charge") < 0);
    reset();
    start();
    regs[2] = 0xa2;
    step(500);
    assert(!armed && live.reason == CONFIG_ERROR);
    reset();
    start();
    regs[9] = 0x20;
    no_charge = true; /* Thermal shutdown stops the charger. */
    step(500);
    assert(!armed && live.reason == PHASE_ERROR && live.history == 0x20);
    reset();
    start();
    read_error = true;
    step(500);
    assert(!armed && live.reason == IO);
    reset();
    start();
    regs[8] = 0x5d;
    step(500);
    assert(!armed && live.mode == STOPPING);
    reset();
    no_charge = true;
    assert(CMD("verify") == 6);
    step(500);
    step(1000);
    assert(live.reason == PHASE_ERROR && !armed);
    for (int i = 0; i < 10; i++) {
        reset();
        if (i == 0)
            mock_mv = 0;
        if (i == 1)
            mock_mv = 2700;
        if (i == 2)
            mock_mv = 4300;
        if (i == 3)
            regs[5] = 0;
        if (i == 4)
            regs[4] = 0x7f;
        if (i == 5)
            regs[9] = 0x86;
        if (i == 6)
            regs[10] = 0;
        if (i == 7)
            regs[11] = 0;
        if (i == 8)
            regs[8] |= 2;
        if (i == 9)
            fail_write = writes + 2;
        assert(CMD("verify") == 6);
        step(500);
        assert(live.mode == LOCKED && !armed && CMD("charge") < 0);
    }
}
