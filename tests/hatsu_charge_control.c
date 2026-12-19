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
    uint32_t OUTCLR, OUT, IN, PIN_CNF[16];
} port, port0;
#define NRF_P0 (&port0)
static int activity;
#define ZMK_ACTIVITY_SLEEP 2
#define zmk_activity_get_state() activity
static bool usb, armed, suspended, stuck, no_charge, read_error;
static int fault_reads;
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
struct hatsu_charge_changed {
    bool active;
};
#define raise_hatsu_charge_changed(x) ((void)(x))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define sys_get_le16(b) ((b)[0] + 256 * (b)[1])
typedef int atomic_t;
#define atomic_get(x) (*(x))
static int atomic_set(atomic_t *v, int n) {
    int old = *v;
    *v = n;
    return old;
}
static bool atomic_cas(atomic_t *v, int old, int n) {
    if (*v != old)
        return false;
    *v = n;
    return true;
}
static int i2c_reg_read_byte(const struct device *, uint16_t, uint8_t, uint8_t *);
static int i2c_reg_write_byte(const struct device *, uint16_t, uint8_t, uint8_t);
#include "src/hatsu_charger.c"

static int i2c_reg_read_byte(const struct device *d, uint16_t addr, uint8_t reg, uint8_t *v) {
    assert(d == &dev && addr == 0x6b && reg < 12);
    if (read_error && (reg == 2 || reg == 10))
        return -1;
    *v = regs[reg];
    if (reg == 9) {
        fault_reads++;
        regs[reg] = 0;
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
    poll_charge(NULL);
    if (port.PIN_CNF[PIN] == SINK_LOW) {
        assert(armed && (qi_selected() ? !usb && !port0.IN && !activity : usb && !suspended));
        assert(regs[1] == ENABLE && regs[3] == 0 && regs[5] == 0x9f);
        assert(now - last_kick < 40000);
        assert(regs[2] == (live.mode == PROBING ? CHECK : FAST));
    }
}
#define CMD(s) write_control(NULL, NULL, s, sizeof(s) - 1, 0, 0)
static void reset(void) {
    port0.IN = activity = 0;
#ifdef HATSU_HAS_QI
    qi_session = 0;
    battery_samples_needed = 0;
#endif
    usb = true;
    suspended = armed = stuck = no_charge = read_error = false;
    now = deadline = fault_reads = writes = fail_write = expired = request = session_active =
        charging = entered = next_kick = 0;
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
static void test_auto(void) {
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
    uint8_t response[21];
    assert(read_control(NULL, NULL, response, sizeof(response), 0) == 21);
    assert(response[20] == (auto_qi ? 12 : 4));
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
    step(2000);
    assert(live.mode == PROBING && armed);
    step(1000);
    assert(live.mode == VERIFYING && !armed);
    for (int i = 0; i < 110; i++)
        step(500);
    assert(live.mode == READY && !armed);
    step(500);
    step(500);
    assert(live.mode == CHARGING && armed && hatsu_charge_active());
}
static void test_qi(void) {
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
        regs[8] = 0x5d;
        step(500);
        assert(!armed && live.mode == STOPPING);
    }
}
#endif
int main(void) {
    if (automatic) {
        test_auto();
#ifdef HATSU_HAS_QI
        test_qi();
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
