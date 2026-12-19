/* SPDX-License-Identifier: MIT */

#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/device.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>
#include <zmk/workqueue.h>
#if defined(CONFIG_HATSU_QI_PIN_TRACE) || defined(CONFIG_HATSU_QI_WAKE)
#include <string.h>
#ifdef CONFIG_HATSU_QI_WAKE
#include <zmk/hatsu_charger.h>
#else
#include "hatsu_qi_trace.h"
#endif
#endif
#ifdef CONFIG_HATSU_P109_TEST
#include <hal/nrf_power.h>
#include <zmk/usb.h>
#include <string.h>
#endif

#define VOLTAGE_SERVICE_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xdef6a0d9, 0xd801, 0x467c, 0xbabd, 0x064fe8c8995b))
#define CELL_MV_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x319219d2, 0xce0e, 0x4ef0, 0x9b1e, 0xc2f31e8986be))
#define CHARGER_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xec27a97a, 0x0b27, 0x4dee, 0x897b, 0x9162841f97b9))
#define FAULTS_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x4399354c, 0xc656, 0x4491, 0xaa48, 0x6ab6b8f9de77))

#define SAMPLE_SECONDS 10
#define SGM41511_ADDR 0x6b
#define SGM41511_FAULT 0x09
static const struct device *const gauge = DEVICE_DT_GET(DT_CHOSEN(zmk_battery));
static const struct device *const bus = DEVICE_DT_GET(DT_BUS(DT_CHOSEN(zmk_battery)));

/* Wire order after the result byte. Single-byte reads deliberately skip REG09:
 * reading the fault register would consume latched faults. */
static const uint8_t charger_regs[] = {0x0b, 0x08, 0x0a, 0x00, 0x01, 0x02,
                                       0x03, 0x04, 0x05, 0x06, 0x07};
enum charger_result { UNSAMPLED, SAMPLE_OK, ID_READ_FAILED, UNKNOWN_PART, READ_FAILED };
struct charger_sample {
    uint8_t result;
    uint8_t values[ARRAY_SIZE(charger_regs)];
};
BUILD_ASSERT(sizeof(struct charger_sample) == 12);

static struct k_spinlock sample_lock;
static uint16_t cell_mv;
static struct charger_sample charger;
static int64_t sampled_at;

static enum charger_result identify_charger(uint8_t *id) {
    if (!device_is_ready(bus) ||
        i2c_reg_read_byte(bus, SGM41511_ADDR, charger_regs[0], id) != 0) {
        return ID_READ_FAILED;
    }
    /* Check PN and SGMPART, ignoring revision and reset bits. */
    return (*id & 0x7c) == 0x14 ? SAMPLE_OK : UNKNOWN_PART;
}

static struct charger_sample sample_charger(void) {
    struct charger_sample sample = {0};
    sample.result = identify_charger(&sample.values[0]);
    if (sample.result != SAMPLE_OK) {
        return sample;
    }
    for (size_t i = 1; i < ARRAY_SIZE(charger_regs); i++) {
        if (i2c_reg_read_byte(bus, SGM41511_ADDR, charger_regs[i], &sample.values[i]) != 0) {
            sample.result = READ_FAILED;
            return sample;
        }
    }
    return sample;
}

#ifdef CONFIG_HATSU_USB_CHARGER
/* REG09 belongs to the controller while charge control is enabled. Keep the
 * characteristic handle stable without letting another read clear a fault. */
static ssize_t read_faults(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                           uint16_t len, uint16_t offset) {
    return BT_GATT_ERR(BT_ATT_ERR_READ_NOT_PERMITTED);
}
#else
/* Only the encrypted fault characteristic requests this pair, once per boot.
 * Even a failed transfer may consume history, so never retry automatically. */
enum fault_state {
    FAULT_IDLE, FAULT_PENDING, FAULT_OK, FAULT_ID_ERROR, FAULT_HISTORY_ERROR, FAULT_CURRENT_ERROR
};
struct fault_pair {
    uint8_t state;
    uint8_t history;
    uint8_t current;
};
BUILD_ASSERT(sizeof(struct fault_pair) == 3);
static struct fault_pair faults;

static void capture_faults(struct k_work *work) {
    struct fault_pair pair = {.state = FAULT_ID_ERROR};
    uint8_t id;
    if (identify_charger(&id) == SAMPLE_OK) {
        /* SGM41511 requires two consecutive single-register reads. The
         * temperature bits reflect the TS input at each read, even the first. */
        if (i2c_reg_read_byte(bus, SGM41511_ADDR, SGM41511_FAULT, &pair.history) != 0) {
            pair.state = FAULT_HISTORY_ERROR;
        } else if (i2c_reg_read_byte(bus, SGM41511_ADDR, SGM41511_FAULT, &pair.current) != 0) {
            pair.state = FAULT_CURRENT_ERROR;
        } else {
            pair.state = FAULT_OK;
        }
    }
    k_spinlock_key_t key = k_spin_lock(&sample_lock);
    faults = pair;
    k_spin_unlock(&sample_lock, key);
}
K_WORK_DEFINE(fault_work, capture_faults);

static ssize_t read_faults(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                           uint16_t len, uint16_t offset) {
    k_spinlock_key_t key = k_spin_lock(&sample_lock);
    bool start = faults.state == FAULT_IDLE && offset == 0 && len > 0;
    if (start) {
        faults.state = FAULT_PENDING;
    }
    struct fault_pair pair = faults;
    k_spin_unlock(&sample_lock, key);

    if (start && k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &fault_work) < 0) {
        key = k_spin_lock(&sample_lock);
        faults.state = FAULT_IDLE;
        k_spin_unlock(&sample_lock, key);
        return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
    }
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &pair, sizeof(pair));
}

#endif

static uint16_t measure_cell_mv(void) {
    struct sensor_value voltage;
    uint16_t mv = 0;
    if (device_is_ready(gauge) && sensor_sample_fetch_chan(gauge, SENSOR_CHAN_VOLTAGE) == 0 &&
        sensor_channel_get(gauge, SENSOR_CHAN_VOLTAGE, &voltage) == 0) {
        mv = voltage.val1 * 1000 + voltage.val2 / 1000;
    }
    return mv;
}

#ifdef CONFIG_HATSU_P109_TEST
#define P109_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x82a1058f, 0x3ac8, 0x4dcb, 0xb50b, 0x0a84fdfbd159))
#define TEST_PIN 9
#define PIN_RELEASED (GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos)
#define PIN_LOW (GPIO_PIN_CNF_DIR_Output | (GPIO_PIN_CNF_DRIVE_S0D1 << GPIO_PIN_CNF_DRIVE_Pos))

enum pulse_state {
    PULSE_IDLE, PULSE_PENDING, PULSE_COMPLETE, PULSE_PRECHECK_FAILED, PULSE_LIMIT_FAILED,
    PULSE_ABORTED, PULSE_STOP_UNCONFIRMED, PULSE_RESTORE_FAILED
};

struct pulse_result {
    uint8_t state, before, limited, active, last, after, power, samples;
    uint8_t reg00, reg02, reg03, restored;
    uint8_t before_mv[2], low_mv[2], after_mv[2], elapsed_ms[2];
};
BUILD_ASSERT(sizeof(struct pulse_result) == 20);
static struct pulse_result pulse;

/* The timer ISR can release the line even if I2C or the worker stalls. Only
 * sink current, never drive high. Require the exact reset state before use. */
static void release_pin(struct k_timer *timer) {
    NRF_P1->PIN_CNF[TEST_PIN] = PIN_RELEASED;
}
K_TIMER_DEFINE(pulse_timer, release_pin, NULL);

static bool usb_ready(void) {
    return nrf_power_usbregstatus_vbusdet_get(NRF_POWER) && zmk_usb_is_hid_ready();
}

static bool pin_free(void) {
    return NRF_P1->PIN_CNF[TEST_PIN] == PIN_RELEASED && !(NRF_P1->OUT & BIT(TEST_PIN));
}

/* Restrict the experiment to the observed idle configuration on this unit.
 * REG00 input 100 mA, REG02 fast charge 60 mA, REG03 precharge 60 mA.
 * Preserve all other fields, including termination, voltage and safety timers. */
static const uint8_t original[] = {0x17, 0x1a, 0xa2, 0x22, 0x58, 0x9f, 0x66, 0x4c};
static const uint8_t reduced[] = {0x00, 0x1a, 0x81, 0x02, 0x58, 0x9f, 0x66, 0x4c};

static bool valid_power(const struct charger_sample *s) {
    return s->result == SAMPLE_OK && usb_ready() && (s->values[1] & 0xe6) == 0x44 &&
           (s->values[2] & 0xcc) == 0x80;
}

static bool change_limit(uint8_t reg, uint8_t from, uint8_t to) {
    uint8_t value;
    return i2c_reg_read_byte(bus, SGM41511_ADDR, reg, &value) == 0 && value == from &&
           i2c_reg_write_byte(bus, SGM41511_ADDR, reg, to) == 0 &&
           i2c_reg_read_byte(bus, SGM41511_ADDR, reg, &value) == 0 && value == to;
}

static void run_pulse(struct k_work *work) {
    struct pulse_result r = {.state = PULSE_PRECHECK_FAILED};
    k_spinlock_key_t lock;
    /* This command reserves the same once-per-boot fault capture as --faults.
     * Both run on the low-priority queue. Never act on a previous snapshot. */
    capture_faults(work);
    struct charger_sample s = sample_charger();
    uint16_t mv = measure_cell_mv();
    sys_put_le16(mv, r.before_mv);
    r.before = s.values[1];
    if (k_uptime_get() > 300000 || faults.state != FAULT_OK || (faults.current & 0x7f) || !pin_free() ||
        mv < 3200 || mv > 3500 || !valid_power(&s) || (r.before & 0x18) ||
        memcmp(&s.values[3], original, sizeof(original)) != 0) {
        goto finish;
    }

    r.state = PULSE_LIMIT_FAILED;
    if (!change_limit(2, original[2], reduced[2]) ||
        !change_limit(3, original[3], reduced[3]) ||
        !change_limit(0, original[0], reduced[0])) {
        goto cleanup;
    }
    k_msleep(100);
    s = sample_charger();
    r.limited = s.values[1];
    r.reg00 = s.values[3];
    r.reg02 = s.values[5];
    r.reg03 = s.values[6];
    if (!valid_power(&s) || (r.limited & 0x18) || !pin_free() ||
        memcmp(&s.values[3], reduced, sizeof(reduced)) != 0) {
        goto cleanup;
    }

    r.state = PULSE_ABORTED;
    unsigned int key = irq_lock();
    int64_t start = k_uptime_get();
    k_timer_start(&pulse_timer, K_MSEC(2000), K_NO_WAIT);
    NRF_P1->PIN_CNF[TEST_PIN] = PIN_LOW;
    irq_unlock(key);
    for (int i = 0; i < 20; i++) {
        k_msleep(90);
        if (!usb_ready() || NRF_P1->PIN_CNF[TEST_PIN] != PIN_LOW ||
            (NRF_P1->IN & BIT(TEST_PIN))) {
            break;
        }
        s = sample_charger();
        if (!valid_power(&s) || memcmp(&s.values[3], reduced, sizeof(reduced)) != 0 ||
            NRF_P1->PIN_CNF[TEST_PIN] != PIN_LOW) {
            break;
        }
        r.last = s.values[1];
        r.power = s.values[2];
        r.samples++;
        if ((r.last & 0x18) == 0x08 || (r.last & 0x18) == 0x10) {
            r.active = r.last;
        }
        if (i == 9 || i == 19) {
            mv = measure_cell_mv();
            sys_put_le16(mv, r.low_mv);
            if (mv < 3200 || mv > 3500) {
                break;
            }
        }
        if (i == 19) {
            r.state = PULSE_COMPLETE;
        }
    }
    release_pin(NULL);
    k_timer_stop(&pulse_timer);
    sys_put_le16(k_uptime_get() - start, r.elapsed_ms);

cleanup:
    /* Never raise a limit unless the line is released and charging has
     * stopped. A partial write or I2C error must not trigger a blind restore. */
    k_msleep(350);
    s = sample_charger();
    r.after = s.values[1];
    sys_put_le16(measure_cell_mv(), r.after_mv);
    if (!pin_free() || !valid_power(&s) || (r.after & 0x18)) {
        r.state = PULSE_STOP_UNCONFIRMED;
        if (s.result == SAMPLE_OK && s.values[5] == reduced[2]) {
            /* Request zero fast-charge current if shutdown is uncertain. */
            change_limit(2, reduced[2], reduced[2] & 0xc0);
        }
        goto finish;
    }
    static const uint8_t restore_order[] = {3, 0, 2};
    for (size_t i = 0; i < ARRAY_SIZE(restore_order); i++) {
        uint8_t reg = restore_order[i];
        s = sample_charger();
        if (!pin_free() || !valid_power(&s) || (s.values[1] & 0x18) ||
            (s.values[3 + reg] != original[reg] &&
             !change_limit(reg, reduced[reg], original[reg]))) {
            r.state = PULSE_RESTORE_FAILED;
            goto finish;
        }
    }
    s = sample_charger();
    r.restored = valid_power(&s) && !(s.values[1] & 0x18) &&
                 memcmp(&s.values[3], original, sizeof(original)) == 0;
    if (!r.restored) {
        r.state = PULSE_RESTORE_FAILED;
    }
finish:
    lock = k_spin_lock(&sample_lock);
    pulse = r;
    k_spin_unlock(&sample_lock, lock);
}
K_WORK_DEFINE(pulse_work, run_pulse);

static ssize_t start_pulse(struct bt_conn *conn, const struct bt_gatt_attr *attr, const void *buf,
                           uint16_t len, uint16_t offset, uint8_t flags) {
    static const char command[] = "P109-2s";
    if (flags || offset || len != sizeof(command) - 1 || memcmp(buf, command, len) != 0 ||
        !usb_ready() || k_uptime_get() > 300000) {
        return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
    }
    k_spinlock_key_t lock = k_spin_lock(&sample_lock);
    bool start = pulse.state == PULSE_IDLE && faults.state == FAULT_IDLE;
    if (start) {
        pulse.state = PULSE_PENDING;
        faults.state = FAULT_PENDING;
    }
    k_spin_unlock(&sample_lock, lock);
    if (!start) {
        return BT_GATT_ERR(BT_ATT_ERR_WRITE_NOT_PERMITTED);
    }
    if (k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &pulse_work) < 0) {
        lock = k_spin_lock(&sample_lock);
        pulse.state = PULSE_PRECHECK_FAILED;
        faults.state = FAULT_IDLE;
        k_spin_unlock(&sample_lock, lock);
        return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
    }
    return len;
}

static ssize_t read_pulse(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                          uint16_t len, uint16_t offset) {
    k_spinlock_key_t lock = k_spin_lock(&sample_lock);
    struct pulse_result snapshot = pulse;
    k_spin_unlock(&sample_lock, lock);
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &snapshot, sizeof(snapshot));
}
#endif

static void sample_voltage(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(voltage_work, sample_voltage);

/* Use the same queue as ZMK battery reporting. Keep I2C off the Bluetooth RX
 * thread and continue sampling after the normal battery timer stops at idle. */
static void sample_voltage(struct k_work *work) {
    uint16_t mv = measure_cell_mv();
    struct charger_sample snapshot = sample_charger();
    k_spinlock_key_t key = k_spin_lock(&sample_lock);
    cell_mv = mv;
    charger = snapshot;
    sampled_at = k_uptime_get();
    k_spin_unlock(&sample_lock, key);

    k_work_schedule_for_queue(zmk_workqueue_lowprio_work_q(), &voltage_work,
                              K_SECONDS(SAMPLE_SECONDS));
}

static ssize_t read_voltage(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                            uint16_t len, uint16_t offset) {
    k_spinlock_key_t key = k_spin_lock(&sample_lock);
    uint16_t mv = cell_mv;
    int64_t age_ms = k_uptime_get() - sampled_at;
    k_spin_unlock(&sample_lock, key);

    if (mv == 0 || age_ms >= 2 * SAMPLE_SECONDS * 1000) {
        return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
    }

    uint8_t value[2];
    sys_put_le16(mv, value);
    return bt_gatt_attr_read(conn, attr, buf, len, offset, value, sizeof(value));
}

static ssize_t read_charger(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                            uint16_t len, uint16_t offset) {
    k_spinlock_key_t key = k_spin_lock(&sample_lock);
    struct charger_sample snapshot = charger;
    int64_t age_ms = k_uptime_get() - sampled_at;
    k_spin_unlock(&sample_lock, key);

    if (snapshot.result == UNSAMPLED || age_ms >= 2 * SAMPLE_SECONDS * 1000) {
        return BT_GATT_ERR(BT_ATT_ERR_UNLIKELY);
    }
#if defined(CONFIG_HATSU_QI_PIN_TRACE) || defined(CONFIG_HATSU_QI_WAKE)
    /* Preserve all handles and the original 12 bytes. The live GPIO suffix
     * fits even the minimum ATT MTU and never performs a charger read. */
    uint8_t value[sizeof(snapshot) + 10];
    BUILD_ASSERT(sizeof(value) == 22);
    memcpy(value, &snapshot, sizeof(snapshot));
#ifdef CONFIG_HATSU_QI_WAKE
    hatsu_qi_wake_report(value + sizeof(snapshot));
#else
    BUILD_ASSERT(HATSU_QI_TRACE_SIZE == 10);
    hatsu_qi_trace_read(value + sizeof(snapshot));
#endif
    return bt_gatt_attr_read(conn, attr, buf, len, offset, value, sizeof(value));
#else
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &snapshot, sizeof(snapshot));
#endif
}

#ifdef CONFIG_HATSU_P109_TEST
#define PULSE_CHARACTERISTIC \
    BT_GATT_CHARACTERISTIC(P109_UUID, BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE, \
                           BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT, \
                           read_pulse, start_pulse, NULL),
#else
#define PULSE_CHARACTERISTIC
#endif

/* Sort after the existing static services to preserve their handles. */
BT_GATT_SERVICE_DEFINE(zz_hatsu_voltage, BT_GATT_PRIMARY_SERVICE(VOLTAGE_SERVICE_UUID),
                       BT_GATT_CHARACTERISTIC(CELL_MV_UUID, BT_GATT_CHRC_READ,
                                              BT_GATT_PERM_READ_ENCRYPT, read_voltage, NULL, NULL),
                       BT_GATT_CHARACTERISTIC(CHARGER_UUID, BT_GATT_CHRC_READ,
                                              BT_GATT_PERM_READ_ENCRYPT, read_charger, NULL, NULL),
                       BT_GATT_CHARACTERISTIC(FAULTS_UUID, BT_GATT_CHRC_READ,
                                              BT_GATT_PERM_READ_ENCRYPT, read_faults, NULL, NULL),
                       PULSE_CHARACTERISTIC);

static int voltage_init(void) {
    k_work_schedule_for_queue(zmk_workqueue_lowprio_work_q(), &voltage_work, K_NO_WAIT);
    return 0;
}

SYS_INIT(voltage_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
