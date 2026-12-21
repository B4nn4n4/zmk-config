/* SPDX-License-Identifier: MIT */
/* Hatsu, SGM41511, configured USB host or detected Qi input. The pin must never float:
 * on this board with P1.09 disconnected the charger restarted at watchdog expiry.
 * Keep a weak pull-up on the line and sink it only under a short renewable timer.
 */
#include <string.h>
#include <hal/nrf_power.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zmk/hatsu_charger.h>
#include <zmk/usb.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/sys/atomic.h>
#include <zmk/workqueue.h>
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
#include "hatsu_charge_limit.h"
BUILD_ASSERT(IS_ENABLED(CONFIG_ZMK_BATTERY_REPORTING_FETCH_MODE_LITHIUM_VOLTAGE));
#endif
#if defined(CONFIG_HATSU_QI_TEST) || defined(CONFIG_HATSU_QI_AUTO_CHARGE)
#define HATSU_HAS_QI
#include <zmk/activity.h>
#include <zmk/events/activity_state_changed.h>
#endif

#ifdef CONFIG_BOARD_HATSU_RIGHT_NRF52840_ZMK
/* The peripheral has Zephyr USB and ZMK's USB status callback, but no
 * keyboard HID endpoint or host-facing charger service. */
BUILD_ASSERT(IS_ENABLED(CONFIG_USB_DEVICE_STACK));
BUILD_ASSERT(IS_ENABLED(CONFIG_HATSU_USB_AUTO_CHARGE));
BUILD_ASSERT(IS_ENABLED(CONFIG_HATSU_QI_AUTO_CHARGE));
BUILD_ASSERT(!IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL));
#else
BUILD_ASSERT(IS_ENABLED(CONFIG_BOARD_HATSU_LEFT_NRF52840_ZMK));
#endif
BUILD_ASSERT(CONFIG_USB_MAX_POWER == 250); /* USB 2.0 bMaxPower units are 2 mA. */
BUILD_ASSERT(CONFIG_ZMK_LOW_PRIORITY_THREAD_STACK_SIZE >= 2048);
ZMK_EVENT_IMPL(hatsu_charge_changed);

#define PIN 9
#define PULL_UP (GPIO_PIN_CNF_PULL_Pullup << GPIO_PIN_CNF_PULL_Pos)
#define SINK_LOW                                                                                   \
    (PULL_UP | GPIO_PIN_CNF_DIR_Output | (GPIO_PIN_CNF_DRIVE_S0D1 << GPIO_PIN_CNF_DRIVE_Pos))
#define SGM_ADDR 0x6b
#define WATCHDOG_RESET BIT(6)
#define CHARGE_ENABLE BIT(4)
#define PHASE(reg) (((reg) >> 3) & 3)
#define USB_BUDGET 0x03  /* REG00. 400 mA, below the configured 500 mA allowance. */
#define IDLE_BUDGET 0x00 /* 100 mA */
#define FAST 0x85        /* REG02. 5 x 60 mA, preserving the default boost limit. */
#define CHECK 0x81       /* 60 mA */
#define INHIBIT 0x0a     /* REG01. Default VSYS, CHG_CONFIG and OTG both off. */
#define ENABLE (INHIBIT | CHARGE_ENABLE)
#define CHECK_HOLD_MS 55000
#define SOURCE_SETTLE_MS 2000
#define RECHARGE_MV 4108 /* REG04 0x58, VREG minus the 100 mV recharge threshold. */
#define SESSION_MS (6LL * 60 * 60 * 1000)

static const bool automatic = IS_ENABLED(CONFIG_HATSU_USB_AUTO_CHARGE);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
static const bool auto_qi = true;
#else
static const bool auto_qi = false;
#endif
static const struct device *const gauge = DEVICE_DT_GET(DT_CHOSEN(zmk_battery));
static const struct device *const bus = DEVICE_DT_GET(DT_BUS(DT_CHOSEN(zmk_battery)));

enum mode {
    NO_USB,
    IDLE,
    PROBING,
    VERIFYING,
    READY,
    CHARGING,
    STOPPING,
    DONE,
    LOCKED,
    ARMED,
    SETTLING,
    REPLUG,
    QI_PRESENT,
    QI_LOSS
};
enum reason { OK, IO, PIN_ERROR, POWER, CELL, FAULT, CONFIG_ERROR, PHASE_ERROR, TIMEOUT, STALLED };
enum command { NONE, VERIFY, START, STOP, TEST_QI };
enum sample_result { SAMPLE_IO, SAMPLE_BAD_PROFILE, SAMPLE_NO_VOLTAGE, SAMPLE_OK };

/* REG08 bits 7 and 5 are zero in every successful probe. Use those bits
 * in the wire probe byte to describe REG09 without extending the frame. */
enum fault_capture {
    CAPTURE_ABSENT = BIT(7),
    CAPTURE_HISTORY = BIT(5),
    CAPTURE_PAIR = BIT(7) | BIT(5),
};

/* Single ATT packet. All multibyte values use little-endian wire order. */
struct status {
    uint8_t mode, reason, high, status, power, config, input, current, preterm, target, timer;
    uint8_t history, fault, probe_phase, mv[2], seconds[2], kicks, valid;
};
BUILD_ASSERT(sizeof(struct status) == 20);

static struct status live, published = {.probe_phase = CAPTURE_ABSENT};
static struct k_spinlock lock;
/* Publish phase and source together. qi_session may change during I2C. */
enum charge_source { CHARGE_INACTIVE, CHARGE_USB, CHARGE_QI };
static atomic_t request, expired, charging, display, session_active;
static int64_t entered, next_kick;
static bool reached_high, limit_stopped;
static enum fault_capture fault_capture = CAPTURE_ABSENT;

enum hatsu_charge_display hatsu_charge_display_get(void) { return atomic_get(&display); }
bool hatsu_charge_active(void) { return atomic_get(&charging) != CHARGE_INACTIVE; }
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
bool hatsu_charge_is_qi(void) { return atomic_get(&charging) == CHARGE_QI; }
#endif

/* Match ZMK's lithium_ion_mv_to_pct. Its battery timer stops at idle, but
 * the controller samples the same CW2015 voltage on every powered tick. */
static uint8_t charge_percent(uint16_t mv) {
    if (mv <= 3450)
        return 0;
    if (mv >= 4200)
        return 100;
    return mv * 2 / 15 - 459;
}

uint8_t hatsu_charge_percent(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    uint16_t mv = published.valid ? sys_get_le16(published.mv) : 0;
    k_spin_unlock(&lock, key);
    return charge_percent(mv);
}

static void pin_off(void) { NRF_P1->PIN_CNF[PIN] = PULL_UP; }
static bool pin_high(void) { return (NRF_P1->IN & BIT(PIN)) != 0; }
static bool vbus(void) { return nrf_power_usbregstatus_vbusdet_get(NRF_POWER); }
static bool configured(void) {
    return vbus() && zmk_usb_is_hid_ready() && zmk_usb_get_status() != USB_DC_SUSPEND;
}

#ifdef HATSU_HAS_QI
/* R1.00.26's usb_interrupt_handler reads P0.05. Observe it as an input
 * only. PSEL on the SGM41511 cannot distinguish USB from the receiver. */
#define USB_SENSE 5
/* Leave room for the last 2.5 s gate lease inside the two-minute limit. */
#define QI_SESSION_MS 117000
static atomic_t qi_session;
/* Require several battery-only ticks after losing the receiver so a short
 * dropout on the pad cannot restart a completed or stopped session. */
#define REARM_SAMPLES 4
static uint8_t battery_samples_needed;
static bool cable_pin(void) { return (NRF_P0->IN & BIT(USB_SENSE)) != 0; }
static bool wireless_only(void) {
    return !vbus() && !cable_pin() && zmk_activity_get_state() != ZMK_ACTIVITY_SLEEP;
}
static bool qi_selected(void) { return atomic_get(&qi_session) != 0; }
#else
static bool qi_selected(void) { return false; }
#endif

static bool source_ready(void) {
#ifdef HATSU_HAS_QI
    if (qi_selected())
        return wireless_only();
#endif
    return configured();
}

#ifdef CONFIG_HATSU_QI_WAKE
#define QI_IRQ_PIN 4
#define QI_SLEEP_MARK 0x6d
static uint32_t boot_reason;
static bool sleep_marked, irq_latched, wake_pending, battery_seen;
static atomic_t wake_accepted;
static bool irq_high(void) { return (NRF_P0->IN & BIT(QI_IRQ_PIN)) != 0; }

/* Capture before the GPIO driver can acknowledge PORT events. GPREGRET
 * belongs to UF2. Only consume our own single-use marker in GPREGRET2. */
static int capture_wake(void) {
    boot_reason = NRF_POWER->RESETREAS;
    irq_latched = (NRF_P0->LATCH & BIT(QI_IRQ_PIN)) != 0;
    sleep_marked = NRF_POWER->GPREGRET2 == QI_SLEEP_MARK;
    if (sleep_marked)
        NRF_POWER->GPREGRET2 = 0;
    NRF_P0->PIN_CNF[QI_IRQ_PIN] = 0;
    wake_pending = sleep_marked && irq_latched && boot_reason == POWER_RESETREAS_OFF_Msk;
    return 0;
}
SYS_INIT(capture_wake, PRE_KERNEL_1, 0);
#endif

static int init_gate(void) {
    pin_off();
    NRF_P1->OUTCLR = BIT(PIN);
#ifdef HATSU_HAS_QI
    NRF_P0->PIN_CNF[USB_SENSE] = 0; /* Connected input, no pull or drive. */
#endif
    return 0;
}
SYS_INIT(init_gate, PRE_KERNEL_1, 50);

/* This ISR does not need the workqueue, BLE, or a functioning I2C controller. */
static void expire(struct k_timer *timer) {
    pin_off();
    atomic_set(&expired, 1);
}
K_TIMER_DEFINE(gate_timer, expire, NULL);

static void disarm(void) {
    pin_off();
    k_timer_stop(&gate_timer);
}

static bool read_reg(uint8_t reg, uint8_t *value) {
    return i2c_reg_read_byte(bus, SGM_ADDR, reg, value) == 0;
}

static bool identified(void) {
    uint8_t id;
    return device_is_ready(bus) && read_reg(0x0b, &id) && (id & 0x7c) == 0x14;
}

static bool set_reg(uint8_t reg, uint8_t value) {
    uint8_t actual;
    if (i2c_reg_write_byte(bus, SGM_ADDR, reg, value) != 0 || !read_reg(reg, &actual)) {
        return false;
    }
    /* WD_RST is self clearing. Never touch REG05 or reset the chip. */
    return actual == (reg == 1 ? value & ~WATCHDOG_RESET : value);
}

static bool read_voltage(uint16_t *mv) {
    struct sensor_value v;
    if (!device_is_ready(gauge) || sensor_sample_fetch_chan(gauge, SENSOR_CHAN_VOLTAGE) ||
        sensor_channel_get(gauge, SENSOR_CHAN_VOLTAGE, &v)) {
        return false;
    }
    *mv = v.val1 * 1000 + v.val2 / 1000;
    return true;
}

/* REG09 is intentionally absent. Only the preflight and fault paths
 * consume fault history. Never use a partial snapshot to enable the gate. */
static enum sample_result sample(void) {
    live.valid = 0;
    live.high = pin_high();
    uint16_t mv = 0;
    bool voltage_ok = read_voltage(&mv);
    sys_put_le16(mv, live.mv);
    uint8_t reg6, reg7;
    if (!identified() || !read_reg(8, &live.status) || !read_reg(10, &live.power) ||
        !read_reg(0, &live.input) || !read_reg(1, &live.config) || !read_reg(2, &live.current) ||
        !read_reg(3, &live.preterm) || !read_reg(4, &live.target) || !read_reg(5, &live.timer) ||
        !read_reg(6, &reg6) || !read_reg(7, &reg7)) {
        return SAMPLE_IO;
    }
    live.valid = voltage_ok;
    if (reg6 != 0x66 || reg7 != 0x4c || live.timer != 0x9f || live.target != 0x58 ||
        (live.config & ~CHARGE_ENABLE) != INHIBIT)
        return SAMPLE_BAD_PROFILE;
    return voltage_ok ? SAMPLE_OK : SAMPLE_NO_VOLTAGE;
}

static bool fault_pair(void) {
    uint8_t value;
    fault_capture = CAPTURE_ABSENT;
    live.history = live.fault = 0;
    if (!read_reg(9, &value))
        return false;
    live.history = value;
    fault_capture = CAPTURE_HISTORY;
    if (!read_reg(9, &value))
        return false;
    live.fault = value;
    fault_capture = CAPTURE_PAIR;
    return true;
}

static enum reason health(void) {
    uint16_t mv = sys_get_le16(live.mv);
    if (!live.valid)
        return IO;
    if (!source_ready() || (live.status & 0xe6) != 0x44 || (live.power & 0xc4) != 0x80)
        return POWER;
    if (mv < 3100 || mv > 4250)
        return CELL;
    return OK;
}

static void transition(enum mode mode) {
    live.mode = mode;
    if (mode == NO_USB || mode == LOCKED || mode == ARMED) {
        reached_high = false;
        limit_stopped = false;
    }
    if (mode == NO_USB || mode == DONE || mode == LOCKED || mode == STOPPING)
        atomic_set(&session_active, 0);
    entered = k_uptime_get();
}

static void fail(enum reason why) {
    disarm();
    bool captured = live.mode == QI_LOSS;
    if (live.mode != LOCKED) {
        live.reason = why;
        transition(LOCKED);
    }
    if (identified()) {
        set_reg(1, INHIBIT);
        set_reg(0, IDLE_BUDGET);
        if (!captured && (why == PHASE_ERROR || why == POWER))
            fault_pair();
    }
}

static bool matches(bool probe) {
    return live.config == ENABLE && live.input == (probe ? IDLE_BUDGET : USB_BUDGET) &&
           live.current == (probe ? CHECK : FAST) && live.preterm == 0;
}

static bool service_watchdog(void) {
    if (k_uptime_get() < next_kick)
        return true;
    if (!set_reg(1, ENABLE | WATCHDOG_RESET))
        return false;
    next_kick = k_uptime_get() + 8000;
    live.kicks++;
    return true;
}

static void stop_session(void) {
    disarm();
    if (!identified() || !set_reg(1, INHIBIT) || !set_reg(0, IDLE_BUDGET)) {
        fail(IO);
        return;
    }
    transition(STOPPING);
}

/* request_stop() releases the gate immediately, even during I2C. Consume
 * that request before treating the released pin or inactive phase as a fault. */
static bool handle_pending_stop(void) {
    if (!atomic_cas(&request, STOP, NONE))
        return false;
    if (live.mode != STOPPING)
        stop_session();
    return true;
}

static void record_high(uint16_t mv) {
    if (mv <= 4250 && charge_percent(mv) >= 80)
        reached_high = true;
}

#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
static bool stop_at_limit(uint16_t mv) {
    if (!hatsu_limit_enabled() || charge_percent(mv) < 80 || health() != OK)
        return false;
    stop_session();
    limit_stopped = live.mode == STOPPING;
    return true;
}
#endif

static bool check_start_voltage(uint16_t mv) {
    if (mv < (automatic ? RECHARGE_MV : 4208))
        return true;
    if (automatic)
        stop_session();
    else
        fail(CELL);
    return false;
}

static void begin(bool probe) {
    if (!live.high || PHASE(live.status) || health() != OK) {
        fail(!live.high ? PIN_ERROR : PHASE_ERROR);
        return;
    }
    if (!check_start_voltage(sys_get_le16(live.mv)))
        return;
    if (!fault_pair()) {
        fail(IO);
        return;
    }
    /* A past input transient can be cleared. Reject safety and battery faults. */
    if ((live.fault & 0x7f) || (live.history & 0x6f)) {
        fail(FAULT);
        return;
    }
    /* Gate stays high and charging inhibited throughout configuration. Keep
     * the 4.208 V target, 4.5 V VINDPM, termination, JEITA and six-hour timer.
     * REG03=0 sets both precharge and termination current to 60 mA. */
    if (!set_reg(1, INHIBIT | WATCHDOG_RESET) || !set_reg(0, probe ? IDLE_BUDGET : USB_BUDGET) ||
        !set_reg(2, probe ? CHECK : FAST) || !set_reg(3, 0)) {
        fail(IO);
        return;
    }
    next_kick = 0;
    if (!service_watchdog()) {
        fail(CONFIG_ERROR);
        return;
    }
    if (sample() != SAMPLE_OK || !matches(probe)) {
        fail(live.valid ? CONFIG_ERROR : IO);
        return;
    }
    if (handle_pending_stop())
        return;
    if (!live.high || PHASE(live.status) || health() != OK) {
        fail(CONFIG_ERROR);
        return;
    }
    uint16_t mv = sys_get_le16(live.mv);
    record_high(mv);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    /* Configuration and readback took another voltage sample. */
    if (stop_at_limit(mv))
        return;
#endif
    if (!check_start_voltage(mv))
        return;
    unsigned int key = irq_lock();
    if (source_ready() && pin_high() && !(NRF_P1->OUT & BIT(PIN)) && !atomic_get(&expired) &&
        atomic_get(&request) != STOP) {
        k_timer_start(&gate_timer, K_MSEC(probe ? 1800 : 2500), K_NO_WAIT);
        NRF_P1->PIN_CNF[PIN] = SINK_LOW;
    }
    irq_unlock(key);
    if (NRF_P1->PIN_CNF[PIN] != SINK_LOW) {
        if (!handle_pending_stop())
            fail(PIN_ERROR);
        return;
    }
    transition(probe ? PROBING : CHARGING);
}

static bool battery_only(void) {
    if (!pin_high())
        return false;
#ifdef HATSU_HAS_QI
    if (!wireless_only())
        return false;
#endif

    uint16_t mv;
    uint8_t power, status;
    return read_voltage(&mv) && mv >= 3100 && mv < RECHARGE_MV && identified() &&
           read_reg(10, &power) && read_reg(8, &status) && !(power & BIT(7)) && !(status & 0xfc) &&
           !vbus();
}

/* Only a sample taken on battery can arm an automatic start. A boot with
 * USB attached, suspend/resume and re-enumeration cannot undo a stop. */
static void arm_on_battery(void) {
    if (!automatic || live.mode != NO_USB || atomic_get(&expired))
        return;
    if (!battery_only()) {
#ifdef HATSU_HAS_QI
        if (battery_samples_needed)
            battery_samples_needed = REARM_SAMPLES;
#endif
        return;
    }
#ifdef HATSU_HAS_QI
    if (battery_samples_needed && --battery_samples_needed)
        return;
#endif

    live.probe_phase = 0;
    live.kicks = 0;
    transition(ARMED);
}

#ifdef HATSU_HAS_QI
/* The receiver can lose PG or enter VINDPM between the initial REG0A
 * read and the full sample. Inhibit immediately, exactly as for a power
 * fault. Require a clean battery-only sample on the very next poll. */
static bool possible_qi_removal(void) {
    uint16_t mv = sys_get_le16(live.mv);
    uint8_t input = live.status & 0xe0;
    return auto_qi && qi_selected() && wireless_only() && mv >= 3100 && mv <= 4250 &&
           (input == 0x40 || input == 0) && !(live.status & BIT(1)) && !(live.power & BIT(2)) &&
           (!(live.status & BIT(2)) || !(live.power & BIT(7)) || (live.power & BIT(6))) &&
           matches(live.mode != CHARGING);
}

static void check_qi_loss(void) {
    if (atomic_get(&expired) || k_uptime_get() - entered > 1000 || !wireless_only()) {
        fail(POWER);
        return;
    }
    if (sample() != SAMPLE_OK) {
        fail(live.valid ? POWER : IO);
        return;
    }
    if (!live.high || live.config != INHIBIT || live.input != IDLE_BUDGET || (live.status & 0xfe) ||
        (live.power & 0xfc) || sys_get_le16(live.mv) < 3100 || sys_get_le16(live.mv) > 4250 ||
        !wireless_only()) {
        fail(POWER);
        return;
    }
    atomic_set(&qi_session, 0);
    battery_samples_needed = REARM_SAMPLES;
    transition(NO_USB);
}

/* Only a new input after a battery-only sample can select Qi. A
 * missing USB configuration alone could also be a wall charger or suspend. */
static void check_receiver(void) {
    uint8_t power;
#ifdef CONFIG_HATSU_QI_WAKE
    /* A wake opportunity lasts only through the first controller poll.
     * A missing receiver, ordinary boot or wired source cannot use it later. */
    bool resume = wake_pending && live.mode == NO_USB && !atomic_get(&expired) &&
                  k_uptime_get() < 5000 && irq_high();
    wake_pending = false;
#endif
    bool sampled_power = (live.mode == ARMED || (auto_qi && live.mode == NO_USB)) &&
                         device_is_ready(bus) && wireless_only() && read_reg(10, &power);
    /* A powered-pad boot can reject Qi without ever selecting a session.
     * Require the same sustained removal as after an active session. */
    if (live.mode == NO_USB && sampled_power && (power & BIT(7)))
        battery_samples_needed = REARM_SAMPLES;
#ifdef CONFIG_HATSU_QI_WAKE
    battery_seen = sampled_power && !(power & 0xfc);
#endif
    if (sampled_power && (power & BIT(7)) && sample() == SAMPLE_OK && live.high &&
        !PHASE(live.status) && wireless_only() && (live.status & 0xe6) == 0x44 &&
        (live.power & 0xc4) == 0x80) {
#ifdef CONFIG_HATSU_QI_WAKE
        /* health() requires an already selected source. Qualify the cell
         * here, then run all normal health checks with Qi selected. */
        if (resume && sys_get_le16(live.mv) >= 3100 && sys_get_le16(live.mv) < RECHARGE_MV) {
            atomic_set(&wake_accepted, 1);
            transition(ARMED);
        }
#endif
        /* A high cell cannot arm a new charge. Still apply the selected
         * indicator policy without allowing this path to resume charging. */
        if (live.mode == NO_USB &&
            (sys_get_le16(live.mv) < RECHARGE_MV || sys_get_le16(live.mv) > 4250))
            return;
        atomic_set(&qi_session, 1);
        if (live.mode == ARMED)
            transition(QI_PRESENT);
        else
            stop_session();
        return;
    }

    if (!qi_selected())
        return;
    if (wireless_only()) {
        if (!read_reg(10, &power)) {
            disarm();
            atomic_set(&qi_session, 0);
            fail(IO);
            return;
        }
        if (power & BIT(7))
            return;
    }

    /* Stop before switching sources. Never carry a Qi request into USB. */
    disarm();
    atomic_set(&qi_session, 0);
    if (auto_qi)
        battery_samples_needed = REARM_SAMPLES;
    if (live.mode != LOCKED) {
        if (!identified() || !set_reg(1, INHIBIT) || !set_reg(0, IDLE_BUDGET))
            fail(IO);
        else
            transition(NO_USB);
    }
}
#endif

static void tick(void) {
    enum command cmd = atomic_set(&request, NONE);
#ifdef HATSU_HAS_QI
    if (live.mode == QI_LOSS)
        check_qi_loss();
    else
        check_receiver();
#endif
    int64_t elapsed = k_uptime_get() - entered;
    if (!vbus() && !qi_selected()) {
        disarm();
        live.valid = 0;
        if (live.mode != NO_USB && live.mode != LOCKED && live.mode != ARMED) {
            if (identified())
                set_reg(1, INHIBIT);
            transition(NO_USB);
        }
        arm_on_battery();
        return;
    }
    if (live.mode == LOCKED) {
        pin_off();
        /* Charger readback can still confirm software inhibit if the gauge failed. */
        enum sample_result result = sample();
        if ((result == SAMPLE_OK || result == SAMPLE_NO_VOLTAGE) &&
            ((live.config & CHARGE_ENABLE) || PHASE(live.status))) {
            set_reg(1, INHIBIT);
        }
        return;
    }
    if (atomic_get(&expired)) {
        fail(STALLED);
        return;
    }
    /* Keep the battery qualification through initial USB enumeration only.
     * Once SETTLING starts, losing configuration consumes this attempt. */
    if (live.mode == ARMED && !configured() && cmd != STOP)
        return;
    if (cmd == STOP || !source_ready()) {
        if (live.mode != NO_USB && live.mode != STOPPING)
            stop_session();
        if (!source_ready()) {
            live.valid = 0;
            disarm();
            if (live.mode != LOCKED)
                transition(NO_USB);
            return;
        }
        if (cmd == STOP)
            return;
    }
    if (sample() != SAMPLE_OK) {
        fail(live.valid ? CONFIG_ERROR : IO);
        return;
    }
    if (handle_pending_stop())
        return;
    const bool running = live.mode == CHARGING || live.mode == PROBING;
    if (live.high == running) {
        fail(PIN_ERROR);
        return;
    }
    const int phase = PHASE(live.status);
    uint16_t mv = sys_get_le16(live.mv);
    record_high(mv);
    if (live.mode == NO_USB || live.mode == ARMED || live.mode == QI_PRESENT) {
        if (live.mode == QI_PRESENT) {
            enum reason error = health();
            if (phase || error != OK) {
                fail(phase ? PHASE_ERROR : error);
                return;
            }
            if (!auto_qi && cmd != TEST_QI)
                return;
        }
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
        /* Stop before the probe too. A drop in terminal voltage after stopping
         * must never toggle charging back on during this connection. */
        if (live.mode != NO_USB && !phase && stop_at_limit(mv))
            return;
#endif
        if (!set_reg(1, INHIBIT) || !set_reg(0, IDLE_BUDGET)) {
            fail(IO);
            return;
        }
        if (live.mode == ARMED || live.mode == QI_PRESENT) {
            atomic_set(&session_active, 1);
            transition(SETTLING);
        } else {
            transition(automatic ? REPLUG : IDLE);
        }
        return;
    }
    if (automatic &&
        ((live.mode == SETTLING && elapsed >= SOURCE_SETTLE_MS) || live.mode == READY))
        cmd = live.mode == SETTLING ? VERIFY : START;
    bool profile_active = running || live.mode == VERIFYING;
    if (profile_active || cmd == VERIFY || cmd == START) {
        enum reason error = health();
#ifdef HATSU_HAS_QI
        if (error == POWER && profile_active && possible_qi_removal()) {
            stop_session();
            if (live.mode == STOPPING) {
                if (!fault_pair())
                    fail(IO);
                else if (live.history || live.fault)
                    fail(FAULT);
                else
                    transition(QI_LOSS);
            }
            return;
        }
#endif
        if (error != OK) {
            fail(error);
            return;
        }
    }
    if (profile_active) {
        /* Watchdog service must not consume REG09. A reset changes the
         * validated profile. Power, thermal and phase errors stop the gate
         * before the fault handler retrieves the latched and current pair. */
        if (!matches(live.mode != CHARGING)) {
            fail(CONFIG_ERROR);
            return;
        }
        bool expected_phase = live.mode == VERIFYING ? phase == 0 : phase != 0;
        if (live.mode == PROBING && phase == 3)
            expected_phase = false;
        if (elapsed >= 1000 && !expected_phase) {
            fail(PHASE_ERROR);
            return;
        }
        if (live.mode == CHARGING && phase != 3 && elapsed >= SESSION_MS) {
            fail(TIMEOUT);
            return;
        }
    } else if (phase && (live.mode != STOPPING || elapsed >= 1000)) {
        fail(PHASE_ERROR);
        return;
    }
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    /* Check for faults first and release the gate before watchdog service. */
    if (atomic_get(&session_active) && stop_at_limit(mv))
        return;
#endif
    if (profile_active) {
        if (!service_watchdog()) {
            fail(CONFIG_ERROR);
            return;
        }
        if (live.mode == VERIFYING) {
            /* Prove that the pin alone inhibits charging with CHG_CONFIG=1.
             * Hold past the old 40 s failure while still servicing the watchdog. */
            if (!phase && elapsed >= CHECK_HOLD_MS) {
                if (!set_reg(1, INHIBIT))
                    fail(IO);
                else
                    transition(READY);
            }
            return;
        }
        if (phase == 3 && live.mode == CHARGING) {
            stop_session();
            return;
        }
        if (live.mode == PROBING) {
            if (elapsed >= 1000) {
                live.probe_phase = live.status;
                disarm();
                transition(VERIFYING);
            }
            return;
        }
#ifdef CONFIG_HATSU_QI_TEST
        if (qi_selected() && k_uptime_get() - entered >= QI_SESSION_MS) {
            stop_session();
            return;
        }
#endif
        /* Never reassert a gate released by the deadline or an explicit stop. */
        unsigned int key = irq_lock();
        if (!atomic_get(&expired) && NRF_P1->PIN_CNF[PIN] == SINK_LOW &&
            atomic_get(&request) != STOP && source_ready()) {
            k_timer_start(&gate_timer, K_MSEC(2500), K_NO_WAIT);
        }
        irq_unlock(key);
        return;
    }
    if (live.config != INHIBIT && !set_reg(1, INHIBIT)) {
        fail(IO);
        return;
    }
    if (live.mode == STOPPING && !phase && elapsed >= CHECK_HOLD_MS)
        transition(DONE);
    else if (cmd == VERIFY && (live.mode == IDLE || live.mode == SETTLING))
        begin(true);
    else if (cmd == START && live.mode == READY)
        begin(false);
}

static void poll_charge(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(controller, poll_charge);
static int64_t published_at;
static bool updating;

#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
/* The activity workqueue must never touch I2C or wait for the charger
 * workqueue. A short grace period lets the indicator clear on removal.
 * If polling stalls, normal sleep resumes without another callback. */
static int64_t qi_awake_until;
static bool published_limit_stop;

bool hatsu_qi_keep_awake(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    int64_t until = qi_awake_until;
    k_spin_unlock(&lock, key);
    return k_uptime_get() < until;
}
#endif

#ifdef CONFIG_HATSU_QI_WAKE
static bool published_battery;
#ifdef CONFIG_HATSU_QI_WAKE_TEST
static int64_t test_until;
#endif

/* Called with lock held. Never perform bus transactions during suspend. */
static bool can_arm_wake(void) {
    return published.mode == ARMED && published_battery && k_uptime_get() - published_at < 1500 &&
           !vbus() && !cable_pin() && !qi_selected() && !atomic_get(&session_active) &&
           !atomic_get(&expired) && !atomic_get(&request) && pin_high() && irq_high() &&
           NRF_POWER->GPREGRET2 == 0;
}

void hatsu_qi_prepare_sleep(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    pin_off();
    if (can_arm_wake()) {
        /* Both registers are write-one-to-clear. Keep the matrix LATCH
         * bits untouched. A stuck-low charger line must not cause a loop. */
        NRF_POWER->RESETREAS = NRF_POWER->RESETREAS;
        NRF_P0->LATCH = BIT(QI_IRQ_PIN);
        NRF_POWER->GPREGRET2 = QI_SLEEP_MARK;
        NRF_P0->PIN_CNF[QI_IRQ_PIN] = GPIO_PIN_CNF_SENSE_Low << GPIO_PIN_CNF_SENSE_Pos;
    }
    k_spin_unlock(&lock, key);
}

#ifdef CONFIG_HATSU_QI_WAKE_TEST
bool hatsu_qi_short_sleep(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool shorten = k_uptime_get() < test_until && can_arm_wake();
    k_spin_unlock(&lock, key);
    return shorten;
}
#endif

void hatsu_qi_wake_report(uint8_t out[10]) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    out[0] = 'W';
    out[1] = sleep_marked | (irq_latched << 1) | (atomic_get(&wake_accepted) << 2) |
             (irq_high() << 3) | (can_arm_wake() << 4);
#ifdef CONFIG_HATSU_QI_WAKE_TEST
    out[1] |= BIT(5) | ((k_uptime_get() < test_until) << 6);
#endif
    sys_put_le32(boot_reason, out + 2);
    sys_put_le32(k_uptime_get() / 1000, out + 6);
    k_spin_unlock(&lock, key);
}
#endif

static void poll_charge(struct k_work *work) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    updating = true;
    k_spin_unlock(&lock, key);
    tick();
    live.high = pin_high();
    bool dark = limit_stopped;
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    /* Also cover an already full cell that never armed a charge. Keep a
     * limit stop dark even after the terminal voltage settles below 80%. */
    dark |= reached_high && hatsu_limit_enabled() && !atomic_get(&session_active);
#endif
    int64_t now = k_uptime_get();
    sys_put_le16(MIN((now - entered) / 1000, 65535), live.seconds);
    key = k_spin_lock(&lock);
    updating = false;
#ifdef CONFIG_HATSU_QI_WAKE
    published_battery = battery_seen;
    /* After a long Qi session inactivity may already exceed one hour.
     * Allow the four battery-only samples to finish before suspending. */
    if (live.mode == NO_USB && published.mode != NO_USB && battery_samples_needed &&
        qi_awake_until > now)
        qi_awake_until = now + 5500;
    if (live.mode == ARMED)
        qi_awake_until = 0;
#endif
    published = live;
    published.probe_phase |= fault_capture;
    published_at = now;
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    published_limit_stop = limit_stopped;
    /* Finish the 55 s off check even at the limit. Once verified, only
     * the unlimited solid green indication still needs a wake guard. */
    if (qi_selected() && live.valid && (live.power & BIT(7)) && (live.status & BIT(2)) &&
        (atomic_get(&session_active) || live.mode == STOPPING || (reached_high && !dark))) {
        qi_awake_until = now + 2500;
    }
#endif
    k_spin_unlock(&lock, key);

    bool active = live.valid && (vbus() || qi_selected()) &&
                  (PHASE(live.status) == 1 || PHASE(live.status) == 2);
    enum hatsu_charge_display state = HATSU_ON_BATTERY;
    if (vbus() || qi_selected()) {
        if (!dark && live.valid && reached_high)
            state = HATSU_CHARGE_GREEN;
        else if (!dark && (active || (auto_qi && qi_selected() && atomic_get(&session_active))))
            state = qi_selected() ? HATSU_QI_PULSE : HATSU_CHARGE_PULSE;
        else
            state = HATSU_POWERED;
    }
    enum charge_source source = !active ? CHARGE_INACTIVE : (qi_selected() ? CHARGE_QI : CHARGE_USB);
    bool source_changed = atomic_set(&charging, source) != (int)source;
    if (atomic_set(&display, state) != (int)state || source_changed) {
        raise_hatsu_charge_changed((struct hatsu_charge_changed){.active = active});
    }
    int delay = live.mode == PROBING                          ? 250
                : (live.mode == NO_USB || live.mode == ARMED) ? 1000
                                                              : 500;
    k_work_schedule_for_queue(zmk_workqueue_lowprio_work_q(), &controller, K_MSEC(delay));
}

#ifndef CONFIG_BOARD_HATSU_RIGHT_NRF52840_ZMK
static ssize_t read_control(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                            uint16_t len, uint16_t offset) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    struct status snapshot = published;
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    bool capped = published_limit_stop;
#endif
    int64_t age = k_uptime_get() - published_at;
    k_spin_unlock(&lock, key);
    if (age >= 2500)
        return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
#ifdef HATSU_HAS_QI
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    uint8_t response[sizeof(snapshot) + 2];
#else
    uint8_t response[sizeof(snapshot) + 1];
#endif
    memcpy(response, &snapshot, sizeof(snapshot));
    response[sizeof(snapshot)] =
        vbus() | (cable_pin() << 1) | (qi_selected() << 2) | (auto_qi << 3);
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    response[sizeof(snapshot)] |= BIT(7) | (hatsu_qi_keep_awake() << 4) |
                                  ((zmk_activity_get_state() == ZMK_ACTIVITY_IDLE) << 5) |
                                  ((hatsu_charge_display_get() == HATSU_CHARGE_GREEN) << 6);
    response[sizeof(snapshot) + 1] = hatsu_limit_status() | (capped << 6);
#endif
    return bt_gatt_attr_read(conn, attr, buf, len, offset, response, sizeof(response));
#else
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &snapshot, sizeof(snapshot));
#endif
}

#endif

static void request_stop(void) {
    atomic_set(&request, STOP);
    pin_off();
}

#ifndef CONFIG_BOARD_HATSU_RIGHT_NRF52840_ZMK
/* Only the manual modes depend on a Bluetooth supervisor. */
static void disconnected(struct bt_conn *conn, uint8_t reason) {
    if ((!automatic || (qi_selected() && !auto_qi)) && atomic_get(&session_active))
        request_stop();
}
BT_CONN_CB_DEFINE(charger_connections) = {.disconnected = disconnected};
#endif

static int usb_event(const zmk_event_t *event) {
    if (atomic_get(&session_active) && !source_ready())
        request_stop();
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(hatsu_usb_gate, usb_event);
ZMK_SUBSCRIPTION(hatsu_usb_gate, zmk_usb_conn_state_changed);
#ifdef HATSU_HAS_QI
ZMK_SUBSCRIPTION(hatsu_usb_gate, zmk_activity_state_changed);
#endif

#ifndef CONFIG_BOARD_HATSU_RIGHT_NRF52840_ZMK
static ssize_t write_control(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
                             uint16_t len, uint16_t offset, uint8_t flags) {
    if (offset || flags)
        return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
    if (len == 4 && !memcmp(buf, "stop", 4)) {
        request_stop();
        return len;
    }
#ifdef CONFIG_HATSU_QI_WAKE_TEST
    if (len == 10 && !memcmp(buf, "sleep-test", 10)) {
        k_spinlock_key_t key = k_spin_lock(&lock);
        bool allowed = can_arm_wake() && !updating && test_until == 0;
        if (allowed)
            test_until = k_uptime_get() + 90000;
        k_spin_unlock(&lock, key);
        return allowed ? len : BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
    }
#endif
#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
    if (len == 7 && !memcmp(buf, "limit:", 6)) {
        uint8_t value = ((const uint8_t *)buf)[6];
        if (value > LIMIT_OFF || !hatsu_limit_request(value))
            return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
        return len;
    }
#endif
    enum command cmd = NONE;
    enum mode required = IDLE;
#ifdef CONFIG_HATSU_QI_TEST
    if (len == 7 && !memcmp(buf, "qi-test", 7) && qi_selected() && wireless_only()) {
        cmd = TEST_QI;
        required = QI_PRESENT;
    }
#endif
    if (!automatic && len == 6 && !memcmp(buf, "verify", 6))
        cmd = VERIFY;
    if (!automatic && len == 6 && !memcmp(buf, "charge", 6)) {
        cmd = START;
        required = READY;
    }
    if (!cmd || !source_ready())
        return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);

    k_spinlock_key_t key = k_spin_lock(&lock);
    bool accepted = !updating && published.mode == required && published.valid && published.high &&
                    k_uptime_get() - published_at < 1500 && atomic_cas(&request, NONE, cmd);
    if (accepted)
        atomic_set(&session_active, 1);
    k_spin_unlock(&lock, key);
    return accepted ? len : BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
}

#define SERVICE_UUID                                                                               \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x5f81c647, 0x9ff0, 0x4967, 0xb36e, 0x14f024d0479f))
#define CONTROL_UUID                                                                               \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x122b16e4, 0x2904, 0x40d1, 0x973e, 0xab0d508967fd))
BT_GATT_SERVICE_DEFINE(zzz_hatsu_charge, BT_GATT_PRIMARY_SERVICE(SERVICE_UUID),
                       BT_GATT_CHARACTERISTIC(CONTROL_UUID, BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
                                              BT_GATT_PERM_READ_ENCRYPT |
                                                  BT_GATT_PERM_WRITE_ENCRYPT,
                                              read_control, write_control, NULL));
#endif

static int controller_init(void) {
    k_work_schedule_for_queue(zmk_workqueue_lowprio_work_q(), &controller, K_NO_WAIT);
    return 0;
}
SYS_INIT(controller_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
