/* SPDX-License-Identifier: MIT */

#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zmk/workqueue.h>

#define VOLTAGE_SERVICE_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xdef6a0d9, 0xd801, 0x467c, 0xbabd, 0x064fe8c8995b))
#define CELL_MV_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0x319219d2, 0xce0e, 0x4ef0, 0x9b1e, 0xc2f31e8986be))

#define SAMPLE_SECONDS 10
static const struct device *const gauge = DEVICE_DT_GET(DT_CHOSEN(zmk_battery));
static struct k_spinlock sample_lock;
static uint16_t cell_mv;
static int64_t sampled_at;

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

    k_spinlock_key_t key = k_spin_lock(&sample_lock);
    cell_mv = mv;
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

/* Sort after the existing static services to preserve their handles. */
BT_GATT_SERVICE_DEFINE(zz_hatsu_voltage, BT_GATT_PRIMARY_SERVICE(VOLTAGE_SERVICE_UUID),
                       BT_GATT_CHARACTERISTIC(CELL_MV_UUID, BT_GATT_CHRC_READ,
                                              BT_GATT_PERM_READ_ENCRYPT, read_voltage, NULL, NULL));

static int voltage_init(void) {
    k_work_schedule_for_queue(zmk_workqueue_lowprio_work_q(), &voltage_work, K_NO_WAIT);
    return 0;
}

SYS_INIT(voltage_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
