/*
 * FIDO2 / CTAP2 passkey authenticator over BLE GATT (FIDO service 0xFFFD).
 * Central-only POC: exposes encrypted FIDO GATT characteristics alongside ZMK
 * HOG, uses Zephyr PSA Crypto (ES256/ECDH/AES-256-CBC/SHA-256), NVS settings
 * for master key, sign counter, ClientPIN state, and discoverable credentials,
 * and swallows one keypress for User Presence (UP).
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <psa/crypto.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>

#include "passkey_ctap2.h"

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define PASSKEY_CTRL_POINT_LEN 64
#define PASSKEY_UP_TIMEOUT_MS 30000
#define PASSKEY_KEEPALIVE_MS 100
#define PASSKEY_THREAD_STACK_SIZE 4096
#define PASSKEY_THREAD_PRIO K_LOWEST_APPLICATION_THREAD_PRIO

/* Standard FIDO BLE GATT UUIDs */
#define FIDO_SERVICE_UUID BT_UUID_DECLARE_16(0xfffd)
#define FIDO_CTRL_POINT_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xf1d0fff1, 0xdeaa, 0xecee, 0xb42f, 0xc9ba7ed623bb))
#define FIDO_STATUS_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xf1d0fff2, 0xdeaa, 0xecee, 0xb42f, 0xc9ba7ed623bb))
#define FIDO_CTRL_POINT_LEN_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xf1d0fff3, 0xdeaa, 0xecee, 0xb42f, 0xc9ba7ed623bb))
#define FIDO_SVC_REV_BITFIELD_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE(0xf1d0fff4, 0xdeaa, 0xecee, 0xb42f, 0xc9ba7ed623bb))

/* Bit 5 (0x20) = FIDO2 */
#define FIDO_REV_FIDO2 0x20

static const uint8_t hatsu_poc_aaguid[16] = {
    'H', 'A', 'T', 'S', 'U', '-', 'P', 'A', 'S', 'S', 'K', 'E', 'Y', '0', '1', 0x00,
};

static struct k_mutex state_lock;
static struct bt_conn *active_conn;
static bool status_notify_enabled;
static bool request_busy;
static uint8_t selected_revision = FIDO_REV_FIDO2;

static struct fido_ble_rx rx_state;
static uint8_t pending_cmd;
static uint16_t pending_len;
static uint8_t pending_req[PASSKEY_MAX_MSG_SIZE];
static uint8_t resp_buf[PASSKEY_MAX_MSG_SIZE];

static K_SEM_DEFINE(req_sem, 0, 1);
static K_SEM_DEFINE(up_sem, 0, 1);
static atomic_t up_waiting;
static atomic_t up_cancelled;
static atomic_t swallow_release;
static uint32_t swallowed_pos;
static enum passkey_up_result up_result = PASSKEY_UP_TIMEOUT;

static struct passkey_authenticator authenticator;
static uint32_t sign_counter;
static bool crypto_ready;

static const struct bt_gatt_attr *status_value_attr(void);

static bool psa_random_cb(void *ctx, uint8_t *out, size_t len) {
    ARG_UNUSED(ctx);
    return psa_generate_random(out, len) == PSA_SUCCESS;
}

static bool psa_sha256_cb(void *ctx, const uint8_t *data, size_t len, uint8_t out[32]) {
    ARG_UNUSED(ctx);
    size_t out_len = 0;
    return psa_hash_compute(PSA_ALG_SHA_256, data, len, out, 32, &out_len) == PSA_SUCCESS &&
           out_len == 32;
}

static bool psa_p256_pubkey_cb(void *ctx, const uint8_t priv[32], uint8_t pub_x[32],
                               uint8_t pub_y[32]) {
    ARG_UNUSED(ctx);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_SHA_256));

    psa_key_id_t key_id = 0;
    if (psa_import_key(&attr, priv, 32, &key_id) != PSA_SUCCESS) {
        return false;
    }

    uint8_t pub[65];
    size_t pub_len = 0;
    psa_status_t st = psa_export_public_key(key_id, pub, sizeof(pub), &pub_len);
    psa_destroy_key(key_id);
    if (st != PSA_SUCCESS || pub_len != sizeof(pub) || pub[0] != 0x04) {
        return false;
    }
    memcpy(pub_x, pub + 1, 32);
    memcpy(pub_y, pub + 33, 32);
    return true;
}

static bool psa_p256_sign_cb(void *ctx, const uint8_t priv[32], const uint8_t hash[32],
                             uint8_t sig_rs[64]) {
    ARG_UNUSED(ctx);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_HASH);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDSA(PSA_ALG_SHA_256));

    psa_key_id_t key_id = 0;
    if (psa_import_key(&attr, priv, 32, &key_id) != PSA_SUCCESS) {
        return false;
    }

    size_t sig_len = 0;
    psa_status_t st =
        psa_sign_hash(key_id, PSA_ALG_ECDSA(PSA_ALG_SHA_256), hash, 32, sig_rs, 64, &sig_len);
    psa_destroy_key(key_id);
    return st == PSA_SUCCESS && sig_len == 64;
}

static bool psa_p256_ecdh_cb(void *ctx, const uint8_t priv[32], const uint8_t peer_x[32],
                             const uint8_t peer_y[32], uint8_t shared_x[32]) {
    ARG_UNUSED(ctx);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DERIVE);
    psa_set_key_algorithm(&attr, PSA_ALG_ECDH);

    psa_key_id_t key_id = 0;
    if (psa_import_key(&attr, priv, 32, &key_id) != PSA_SUCCESS) {
        return false;
    }

    uint8_t peer_pub[65];
    peer_pub[0] = 0x04;
    memcpy(peer_pub + 1, peer_x, 32);
    memcpy(peer_pub + 33, peer_y, 32);

    size_t out_len = 0;
    psa_status_t st = psa_raw_key_agreement(PSA_ALG_ECDH, key_id, peer_pub, sizeof(peer_pub),
                                            shared_x, 32, &out_len);
    psa_destroy_key(key_id);
    return st == PSA_SUCCESS && out_len == 32;
}

static bool psa_aes256_cbc_op(bool encrypt, const uint8_t key[32], const uint8_t *in, uint8_t *out,
                              size_t len) {
    if (len == 0 || (len % 16) != 0) {
        return false;
    }
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, 256);
    psa_set_key_usage_flags(&attr, encrypt ? PSA_KEY_USAGE_ENCRYPT : PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, PSA_ALG_CBC_NO_PADDING);

    psa_key_id_t key_id = 0;
    if (psa_import_key(&attr, key, 32, &key_id) != PSA_SUCCESS) {
        return false;
    }

    static const uint8_t zero_iv[16] = {0};
    psa_cipher_operation_t op = PSA_CIPHER_OPERATION_INIT;
    psa_status_t st = encrypt ? psa_cipher_encrypt_setup(&op, key_id, PSA_ALG_CBC_NO_PADDING)
                              : psa_cipher_decrypt_setup(&op, key_id, PSA_ALG_CBC_NO_PADDING);
    size_t out_len = 0, fin_len = 0;
    if (st == PSA_SUCCESS) {
        st = psa_cipher_set_iv(&op, zero_iv, sizeof(zero_iv));
    }
    if (st == PSA_SUCCESS) {
        st = psa_cipher_update(&op, in, len, out, len, &out_len);
    }
    if (st == PSA_SUCCESS) {
        st = psa_cipher_finish(&op, out + out_len, len - out_len, &fin_len);
    }
    if (st != PSA_SUCCESS) {
        psa_cipher_abort(&op);
    }
    psa_destroy_key(key_id);
    return st == PSA_SUCCESS && (out_len + fin_len) == len;
}

static bool psa_aes256_cbc_encrypt_cb(void *ctx, const uint8_t key[32], const uint8_t *in,
                                      uint8_t *out, size_t len) {
    ARG_UNUSED(ctx);
    return psa_aes256_cbc_op(true, key, in, out, len);
}

static bool psa_aes256_cbc_decrypt_cb(void *ctx, const uint8_t key[32], const uint8_t *in,
                                      uint8_t *out, size_t len) {
    ARG_UNUSED(ctx);
    return psa_aes256_cbc_op(false, key, in, out, len);
}

static uint32_t next_sign_count_cb(void *ctx) {
    ARG_UNUSED(ctx);
    sign_counter++;
    int rc = settings_save_one("passkey/count", &sign_counter, sizeof(sign_counter));
    if (rc) {
        LOG_WRN("Failed to persist passkey sign counter: %d", rc);
    }
    return sign_counter;
}

static int64_t uptime_ms_cb(void *ctx) {
    ARG_UNUSED(ctx);
    return k_uptime_get();
}

static bool save_pin_state_cb(void *ctx, const struct passkey_pin_state *state) {
    ARG_UNUSED(ctx);
    int rc = settings_save_one("passkey/pin", state, sizeof(*state));
    if (rc) {
        LOG_ERR("Failed to persist passkey PIN state: %d", rc);
        return false;
    }
    return true;
}

static void format_rk_key(uint8_t slot, char buf[16]) {
    snprintf(buf, 16, "passkey/rk/%02u", (unsigned int)slot);
}

static bool save_rk_entry_cb(void *ctx, uint8_t slot, const struct passkey_rk_entry *entry) {
    ARG_UNUSED(ctx);
    if (slot >= PASSKEY_RK_MAX_SLOTS) {
        return false;
    }
    char key[16];
    format_rk_key(slot, key);
    int rc = settings_save_one(key, entry, sizeof(*entry));
    if (rc) {
        LOG_ERR("Failed to persist passkey RK slot %u: %d", (unsigned int)slot, rc);
        return false;
    }
    return true;
}

static bool reset_storage_cb(void *ctx, const uint8_t new_master_key[PASSKEY_MASTER_KEY_LEN]) {
    ARG_UNUSED(ctx);
    if (settings_save_one("passkey/master", new_master_key, PASSKEY_MASTER_KEY_LEN) != 0) {
        return false;
    }
    sign_counter = 0;
    (void)settings_save_one("passkey/count", &sign_counter, sizeof(sign_counter));
    (void)settings_delete("passkey/pin");
    for (uint8_t i = 0; i < PASSKEY_RK_MAX_SLOTS; i++) {
        if (authenticator.rk[i].valid) {
            char key[16];
            format_rk_key(i, key);
            (void)settings_delete(key);
        }
    }
    return true;
}

static int notify_chunk(struct bt_conn *conn, const uint8_t *data, size_t len) {
    const struct bt_gatt_attr *attr = status_value_attr();
    for (int attempt = 0; attempt < 20; attempt++) {
        int err = bt_gatt_notify(conn, attr, data, (uint16_t)len);
        if (err == 0) {
            return 0;
        }
        if (err != -ENOMEM && err != -EAGAIN) {
            return err;
        }
        k_msleep(15);
    }
    return -ETIMEDOUT;
}

static void send_ble_message(struct bt_conn *conn, uint8_t cmd, const uint8_t *payload,
                             size_t len) {
    if (!conn || !status_notify_enabled) {
        return;
    }
    uint16_t mtu = bt_gatt_get_mtu(conn);
    size_t max_chunk = (mtu > 3) ? MIN((size_t)(mtu - 3), (size_t)PASSKEY_CTRL_POINT_LEN) : 20;
    if (max_chunk < 20) {
        max_chunk = 20;
    }

    struct fido_ble_tx tx;
    fido_ble_tx_init(&tx, cmd, payload, len);
    uint8_t chunk[PASSKEY_CTRL_POINT_LEN];
    size_t chunk_len;
    while ((chunk_len = fido_ble_tx_next(&tx, chunk, max_chunk)) > 0) {
        int err = notify_chunk(conn, chunk, chunk_len);
        if (err) {
            LOG_WRN("FIDO BLE notify failed: %d", err);
            break;
        }
    }
}

static void send_ble_error(struct bt_conn *conn, uint8_t err_code) {
    if (!conn || !status_notify_enabled) {
        return;
    }
    uint8_t pkt[4] = {FIDO_BLE_CMD_ERROR, 0x00, 0x01, err_code};
    (void)bt_gatt_notify(conn, status_value_attr(), pkt, sizeof(pkt));
}

static enum passkey_up_result wait_up_cb(void *ctx) {
    struct bt_conn *conn = ctx;
    k_sem_reset(&up_sem);
    atomic_set(&up_cancelled, 0);
    up_result = PASSKEY_UP_TIMEOUT;
    atomic_set(&up_waiting, 1);

    int64_t deadline = k_uptime_get() + PASSKEY_UP_TIMEOUT_MS;
    while (k_uptime_get() < deadline) {
        if (atomic_get(&up_cancelled)) {
            atomic_set(&up_waiting, 0);
            return PASSKEY_UP_CANCELLED;
        }
        uint8_t ka = FIDO_BLE_KEEPALIVE_UPNEEDED;
        send_ble_message(conn, FIDO_BLE_CMD_KEEPALIVE, &ka, sizeof(ka));

        if (k_sem_take(&up_sem, K_MSEC(PASSKEY_KEEPALIVE_MS)) == 0) {
            atomic_set(&up_waiting, 0);
            return up_result;
        }
    }

    atomic_set(&up_waiting, 0);
    return PASSKEY_UP_TIMEOUT;
}

static int passkey_position_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (!ev) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    if (ev->state && atomic_cas(&up_waiting, 1, 0)) {
        swallowed_pos = ev->position;
        atomic_set(&swallow_release, 1);
        up_result = PASSKEY_UP_CONFIRMED;
        k_sem_give(&up_sem);
        return ZMK_EV_EVENT_HANDLED;
    }

    if (!ev->state && atomic_get(&swallow_release) && ev->position == swallowed_pos) {
        atomic_set(&swallow_release, 0);
        return ZMK_EV_EVENT_HANDLED;
    }

    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(passkey_up, passkey_position_listener);
ZMK_SUBSCRIPTION(passkey_up, zmk_position_state_changed);

static int passkey_settings_set(const char *name, size_t len, settings_read_cb read_cb,
                                void *cb_arg) {
    if (strcmp(name, "master") == 0) {
        if (len != sizeof(authenticator.master_key) ||
            read_cb(cb_arg, authenticator.master_key, len) != (ssize_t)len) {
            return -EINVAL;
        }
        authenticator.master_key_ready = true;
        return 0;
    }
    if (strcmp(name, "count") == 0) {
        if (len != sizeof(sign_counter) || read_cb(cb_arg, &sign_counter, len) != (ssize_t)len) {
            return -EINVAL;
        }
        return 0;
    }
    if (strcmp(name, "pin") == 0) {
        if (len != sizeof(authenticator.pin) ||
            read_cb(cb_arg, &authenticator.pin, len) != (ssize_t)len) {
            return -EINVAL;
        }
        return 0;
    }
    if (strncmp(name, "rk/", 3) == 0 && name[3] >= '0' && name[3] <= '9' && name[4] >= '0' &&
        name[4] <= '9' && name[5] == '\0') {
        unsigned int slot = (unsigned int)(name[3] - '0') * 10u + (unsigned int)(name[4] - '0');
        if (slot >= PASSKEY_RK_MAX_SLOTS || len != sizeof(authenticator.rk[slot]) ||
            read_cb(cb_arg, &authenticator.rk[slot], len) != (ssize_t)len) {
            return -EINVAL;
        }
        return 0;
    }
    return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(passkey, "passkey", NULL, passkey_settings_set, NULL, NULL);

static bool ensure_ready(void) {
    if (!crypto_ready) {
        if (psa_crypto_init() != PSA_SUCCESS) {
            LOG_ERR("psa_crypto_init failed");
            return false;
        }
        crypto_ready = true;
    }
    if (!authenticator.master_key_ready) {
        if (psa_generate_random(authenticator.master_key, sizeof(authenticator.master_key)) !=
            PSA_SUCCESS) {
            LOG_ERR("Failed to generate passkey master key");
            return false;
        }
        int rc = settings_save_one("passkey/master", authenticator.master_key,
                                   sizeof(authenticator.master_key));
        if (rc) {
            LOG_ERR("Failed to persist passkey master key: %d", rc);
            return false;
        }
        authenticator.master_key_ready = true;
    }
    return true;
}

static void passkey_thread_fn(void *p1, void *p2, void *p3) {
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (true) {
        k_sem_take(&req_sem, K_FOREVER);

        k_mutex_lock(&state_lock, K_FOREVER);
        struct bt_conn *conn = active_conn ? bt_conn_ref(active_conn) : NULL;
        uint8_t cmd = pending_cmd;
        uint16_t len = pending_len;
        k_mutex_unlock(&state_lock);

        if (conn) {
            if (cmd == FIDO_BLE_CMD_PING) {
                send_ble_message(conn, FIDO_BLE_CMD_PING, pending_req, len);
            } else if (cmd == FIDO_BLE_CMD_MSG) {
                uint8_t ka = FIDO_BLE_KEEPALIVE_PROCESSING;
                send_ble_message(conn, FIDO_BLE_CMD_KEEPALIVE, &ka, sizeof(ka));

                size_t resp_len;
                if (ensure_ready()) {
                    authenticator.ops.ctx = conn;
                    resp_len = passkey_ctap2_handle(&authenticator, pending_req, len, resp_buf,
                                                    sizeof(resp_buf));
                } else {
                    resp_buf[0] = CTAP1_ERR_OTHER;
                    resp_len = 1;
                }
                send_ble_message(conn, FIDO_BLE_CMD_MSG, resp_buf, resp_len);
            }
            bt_conn_unref(conn);
        }

        k_mutex_lock(&state_lock, K_FOREVER);
        request_busy = false;
        k_mutex_unlock(&state_lock);
    }
}

K_THREAD_DEFINE(passkey_thread, PASSKEY_THREAD_STACK_SIZE, passkey_thread_fn, NULL, NULL, NULL,
                PASSKEY_THREAD_PRIO, 0, 0);

static void status_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value) {
    ARG_UNUSED(attr);
    k_mutex_lock(&state_lock, K_FOREVER);
    status_notify_enabled = (value == BT_GATT_CCC_NOTIFY);
    k_mutex_unlock(&state_lock);
}

static ssize_t write_control_point(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                   const void *buf, uint16_t len, uint16_t offset, uint8_t flags) {
    ARG_UNUSED(attr);
    ARG_UNUSED(flags);
    if (offset != 0 || len == 0 || len > PASSKEY_CTRL_POINT_LEN) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }

    const uint8_t *chunk = buf;
    k_mutex_lock(&state_lock, K_FOREVER);

    if (chunk[0] == FIDO_BLE_CMD_CANCEL) {
        fido_ble_rx_reset(&rx_state);
        if (request_busy) {
            atomic_set(&up_cancelled, 1);
            up_result = PASSKEY_UP_CANCELLED;
            k_sem_give(&up_sem);
        }
        k_mutex_unlock(&state_lock);
        return len;
    }

    if (request_busy) {
        k_mutex_unlock(&state_lock);
        send_ble_error(conn, FIDO_BLE_ERR_OTHER);
        return len;
    }

    if (active_conn != conn) {
        if (active_conn) {
            bt_conn_unref(active_conn);
        }
        active_conn = bt_conn_ref(conn);
        fido_ble_rx_reset(&rx_state);
    }

    enum fido_ble_rx_status st = fido_ble_rx_feed(&rx_state, chunk, len);
    if (st == FIDO_BLE_RX_COMPLETE) {
        pending_cmd = rx_state.cmd;
        pending_len = rx_state.total_len;
        memcpy(pending_req, rx_state.buf, pending_len);
        request_busy = true;
        k_mutex_unlock(&state_lock);
        k_sem_give(&req_sem);
        return len;
    }

    uint8_t err_code = rx_state.error_code;
    k_mutex_unlock(&state_lock);

    if (st == FIDO_BLE_RX_ERROR) {
        send_ble_error(conn, err_code);
    }
    return len;
}

static ssize_t read_control_point_len(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                      void *buf, uint16_t len, uint16_t offset) {
    uint8_t val[2];
    sys_put_be16(PASSKEY_CTRL_POINT_LEN, val);
    return bt_gatt_attr_read(conn, attr, buf, len, offset, val, sizeof(val));
}

static ssize_t read_service_revision(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                     void *buf, uint16_t len, uint16_t offset) {
    uint8_t rev = FIDO_REV_FIDO2;
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &rev, sizeof(rev));
}

static ssize_t write_service_revision(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                      const void *buf, uint16_t len, uint16_t offset,
                                      uint8_t flags) {
    ARG_UNUSED(conn);
    ARG_UNUSED(attr);
    ARG_UNUSED(flags);
    if (offset != 0 || len != 1) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    uint8_t val = *(const uint8_t *)buf;
    if (val != FIDO_REV_FIDO2) {
        return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
    }
    selected_revision = val;
    return len;
}

/* Sort after existing static services (including zz_hatsu_voltage) to preserve handles. */
BT_GATT_SERVICE_DEFINE(
    zzz_zmk_passkey, BT_GATT_PRIMARY_SERVICE(FIDO_SERVICE_UUID),
    BT_GATT_CHARACTERISTIC(FIDO_CTRL_POINT_UUID,
                           BT_GATT_CHRC_WRITE | BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE_ENCRYPT, NULL, write_control_point, NULL),
    BT_GATT_CHARACTERISTIC(FIDO_STATUS_UUID, BT_GATT_CHRC_NOTIFY, BT_GATT_PERM_NONE, NULL, NULL,
                           NULL),
    BT_GATT_CCC(status_ccc_changed, BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT),
    BT_GATT_CHARACTERISTIC(FIDO_CTRL_POINT_LEN_UUID, BT_GATT_CHRC_READ, BT_GATT_PERM_READ_ENCRYPT,
                           read_control_point_len, NULL, NULL),
    BT_GATT_CHARACTERISTIC(FIDO_SVC_REV_BITFIELD_UUID, BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
                           BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT,
                           read_service_revision, write_service_revision, NULL));

static const struct bt_gatt_attr *status_value_attr(void) { return &zzz_zmk_passkey.attrs[4]; }

static void passkey_disconnected(struct bt_conn *conn, uint8_t reason) {
    ARG_UNUSED(reason);
    k_mutex_lock(&state_lock, K_FOREVER);
    if (active_conn == conn) {
        bt_conn_unref(active_conn);
        active_conn = NULL;
        status_notify_enabled = false;
        fido_ble_rx_reset(&rx_state);
        if (request_busy) {
            atomic_set(&up_cancelled, 1);
            up_result = PASSKEY_UP_CANCELLED;
            k_sem_give(&up_sem);
        }
    }
    k_mutex_unlock(&state_lock);
}

BT_CONN_CB_DEFINE(passkey_conn_cb) = {
    .disconnected = passkey_disconnected,
};

static int passkey_ble_init(void) {
    k_mutex_init(&state_lock);
    memcpy(authenticator.aaguid, hatsu_poc_aaguid, sizeof(authenticator.aaguid));
    authenticator.pin.retries = PASSKEY_PIN_MAX_RETRIES;
    authenticator.ops = (struct passkey_ops){
        .random_bytes = psa_random_cb,
        .sha256 = psa_sha256_cb,
        .p256_public_key = psa_p256_pubkey_cb,
        .p256_sign_hash = psa_p256_sign_cb,
        .p256_ecdh = psa_p256_ecdh_cb,
        .aes256_cbc_encrypt = psa_aes256_cbc_encrypt_cb,
        .aes256_cbc_decrypt = psa_aes256_cbc_decrypt_cb,
        .wait_user_presence = wait_up_cb,
        .next_sign_count = next_sign_count_cb,
        .uptime_ms = uptime_ms_cb,
        .save_pin_state = save_pin_state_cb,
        .save_rk_entry = save_rk_entry_cb,
        .reset_storage = reset_storage_cb,
    };
    return 0;
}

SYS_INIT(passkey_ble_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
