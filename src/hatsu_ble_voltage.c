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

#define VOLTAGE_SERVICE_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xdef6a0d9, 0xd801, 0x467c, 0xbabd, 0x064fe8c8995b))
#define CELL_MV_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x319219d2, 0xce0e, 0x4ef0, 0x9b1e, 0xc2f31e8986be))
#define CHARGER_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xec27a97a, 0x0b27, 0x4dee, 0x897b, 0x9162841f97b9))

#define SAMPLE_SECONDS 10
#define SGM41511_ADDR 0x6b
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

static struct charger_sample sample_charger(void) {
    struct charger_sample sample = {.result = ID_READ_FAILED};
    if (!device_is_ready(bus) ||
        i2c_reg_read_byte(bus, SGM41511_ADDR, charger_regs[0], &sample.values[0]) != 0) {
        return sample;
    }
    /* Check PN and SGMPART, ignoring revision and reset bits. */
    if ((sample.values[0] & 0x7c) != 0x14) {
        sample.result = UNKNOWN_PART;
        return sample;
    }
    for (size_t i = 1; i < ARRAY_SIZE(charger_regs); i++) {
        if (i2c_reg_read_byte(bus, SGM41511_ADDR, charger_regs[i], &sample.values[i]) != 0) {
            sample.result = READ_FAILED;
            return sample;
        }
    }
    sample.result = SAMPLE_OK;
    return sample;
}

static void sample_voltage(struct k_work *work);
K_WORK_DELAYABLE_DEFINE(voltage_work, sample_voltage);

/* Use the same queue as ZMK battery reporting. Keep I2C off the Bluetooth RX
 * thread and continue sampling after the normal battery timer stops at idle. */
static void sample_voltage(struct k_work *work) {
    struct sensor_value voltage;
    uint16_t mv = 0;
    if (device_is_ready(gauge) && sensor_sample_fetch_chan(gauge, SENSOR_CHAN_VOLTAGE) == 0 &&
        sensor_channel_get(gauge, SENSOR_CHAN_VOLTAGE, &voltage) == 0) {
        mv = voltage.val1 * 1000 + voltage.val2 / 1000;
    }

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
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &snapshot, sizeof(snapshot));
}

/* Sort after the existing static services to preserve their handles. */
BT_GATT_SERVICE_DEFINE(zz_hatsu_voltage, BT_GATT_PRIMARY_SERVICE(VOLTAGE_SERVICE_UUID),
                       BT_GATT_CHARACTERISTIC(CELL_MV_UUID, BT_GATT_CHRC_READ,
                                              BT_GATT_PERM_READ_ENCRYPT, read_voltage, NULL, NULL),
                       BT_GATT_CHARACTERISTIC(CHARGER_UUID, BT_GATT_CHRC_READ,
                                              BT_GATT_PERM_READ_ENCRYPT, read_charger, NULL, NULL));

static int voltage_init(void) {
    k_work_schedule_for_queue(zmk_workqueue_lowprio_work_q(), &voltage_work, K_NO_WAIT);
    return 0;
}

SYS_INIT(voltage_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
