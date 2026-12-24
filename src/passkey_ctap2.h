/*
 * CTAP2 authenticator core (GetInfo, MakeCredential, GetAssertion,
 * GetNextAssertion, ClientPIN v1, Reset, discoverable credentials) and
 * FIDO BLE framing state machine.
 * Pure C with pluggable crypto, persistence, and user-presence callbacks.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef ZMK_PASSKEY_CTAP2_H_
#define ZMK_PASSKEY_CTAP2_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FIDO_BLE_CMD_PING 0x81
#define FIDO_BLE_CMD_KEEPALIVE 0x82
#define FIDO_BLE_CMD_MSG 0x83
#define FIDO_BLE_CMD_CANCEL 0xbe
#define FIDO_BLE_CMD_ERROR 0xbf

#define FIDO_BLE_KEEPALIVE_PROCESSING 0x01
#define FIDO_BLE_KEEPALIVE_UPNEEDED 0x02

#define FIDO_BLE_ERR_INVALID_CMD 0x01
#define FIDO_BLE_ERR_INVALID_PAR 0x02
#define FIDO_BLE_ERR_INVALID_LEN 0x03
#define FIDO_BLE_ERR_INVALID_SEQ 0x04
#define FIDO_BLE_ERR_MSG_TIMEOUT 0x05
#define FIDO_BLE_ERR_OTHER 0x7f

#define CTAP2_CMD_MAKE_CREDENTIAL 0x01
#define CTAP2_CMD_GET_ASSERTION 0x02
#define CTAP2_CMD_GET_INFO 0x04
#define CTAP2_CMD_CLIENT_PIN 0x06
#define CTAP2_CMD_RESET 0x07
#define CTAP2_CMD_GET_NEXT_ASSERTION 0x08

#define CTAP1_ERR_SUCCESS 0x00
#define CTAP1_ERR_INVALID_COMMAND 0x01
#define CTAP1_ERR_INVALID_PARAMETER 0x02
#define CTAP1_ERR_INVALID_LENGTH 0x03
#define CTAP2_ERR_CBOR_UNEXPECTED_TYPE 0x11
#define CTAP2_ERR_INVALID_CBOR 0x12
#define CTAP2_ERR_MISSING_PARAMETER 0x14
#define CTAP2_ERR_CREDENTIAL_EXCLUDED 0x19
#define CTAP2_ERR_UNSUPPORTED_ALGORITHM 0x26
#define CTAP2_ERR_OPERATION_DENIED 0x27
#define CTAP2_ERR_KEY_STORE_FULL 0x28
#define CTAP2_ERR_UNSUPPORTED_OPTION 0x2b
#define CTAP2_ERR_INVALID_OPTION 0x2c
#define CTAP2_ERR_KEEPALIVE_CANCEL 0x2d
#define CTAP2_ERR_NO_CREDENTIALS 0x2e
#define CTAP2_ERR_USER_ACTION_TIMEOUT 0x2f
#define CTAP2_ERR_NOT_ALLOWED 0x30
#define CTAP2_ERR_PIN_INVALID 0x31
#define CTAP2_ERR_PIN_BLOCKED 0x32
#define CTAP2_ERR_PIN_AUTH_INVALID 0x33
#define CTAP2_ERR_PIN_AUTH_BLOCKED 0x34
#define CTAP2_ERR_PIN_NOT_SET 0x35
#define CTAP2_ERR_PIN_REQUIRED 0x36
#define CTAP2_ERR_PIN_POLICY_VIOLATION 0x37
#define CTAP1_ERR_OTHER 0x7f

#define PASSKEY_MAX_MSG_SIZE 1024
#define PASSKEY_MASTER_KEY_LEN 32
#define PASSKEY_CRED_NONCE_LEN 32
#define PASSKEY_CRED_MAC_LEN 32
#define PASSKEY_CRED_ID_LEN (PASSKEY_CRED_NONCE_LEN + PASSKEY_CRED_MAC_LEN)
#define PASSKEY_COSE_ALG_ES256 (-7)
#define PASSKEY_COSE_ALG_ECDH_ES_HKDF_256 (-25)

#define PASSKEY_PIN_HASH_LEN 16
#define PASSKEY_PIN_TOKEN_LEN 32
#define PASSKEY_PIN_MAX_RETRIES 8
#define PASSKEY_PIN_BOOT_FAIL_LIMIT 3
#define PASSKEY_RESET_WINDOW_MS 10000
#define PASSKEY_NEXT_ASSERTION_MS 30000

#define PASSKEY_RK_MAX_SLOTS 32
#define PASSKEY_RK_USER_ID_MAX 64
#define PASSKEY_RK_USER_NAME_MAX 32

enum passkey_up_result {
    PASSKEY_UP_CONFIRMED = 0,
    PASSKEY_UP_TIMEOUT = 1,
    PASSKEY_UP_CANCELLED = 2,
};

struct passkey_pin_state {
    uint8_t pin_set;
    uint8_t retries;
    uint8_t reserved[2];
    uint8_t pin_hash[PASSKEY_PIN_HASH_LEN];
};

struct passkey_rk_entry {
    uint8_t valid;
    uint8_t user_id_len;
    uint8_t user_name_len;
    uint8_t reserved;
    uint8_t rp_id_hash[32];
    uint8_t nonce[PASSKEY_CRED_NONCE_LEN];
    uint8_t user_id[PASSKEY_RK_USER_ID_MAX];
    char user_name[PASSKEY_RK_USER_NAME_MAX];
};

struct passkey_ops {
    void *ctx;
    bool (*random_bytes)(void *ctx, uint8_t *out, size_t len);
    bool (*sha256)(void *ctx, const uint8_t *data, size_t len, uint8_t out[32]);
    bool (*p256_public_key)(void *ctx, const uint8_t priv[32], uint8_t pub_x[32],
                            uint8_t pub_y[32]);
    bool (*p256_sign_hash)(void *ctx, const uint8_t priv[32], const uint8_t hash[32],
                           uint8_t sig_rs[64]);
    bool (*p256_ecdh)(void *ctx, const uint8_t priv[32], const uint8_t peer_x[32],
                      const uint8_t peer_y[32], uint8_t shared_x[32]);
    bool (*aes256_cbc_encrypt)(void *ctx, const uint8_t key[32], const uint8_t *in, uint8_t *out,
                               size_t len);
    bool (*aes256_cbc_decrypt)(void *ctx, const uint8_t key[32], const uint8_t *in, uint8_t *out,
                               size_t len);
    enum passkey_up_result (*wait_user_presence)(void *ctx, bool reset);
    uint32_t (*next_sign_count)(void *ctx);
    int64_t (*uptime_ms)(void *ctx);
    bool (*save_pin_state)(void *ctx, const struct passkey_pin_state *state);
    bool (*save_rk_entry)(void *ctx, uint8_t slot, const struct passkey_rk_entry *entry);
    bool (*reset_storage)(void *ctx, const uint8_t new_master_key[PASSKEY_MASTER_KEY_LEN]);
};

struct passkey_next_assertion {
    uint8_t count;
    uint8_t index;
    uint8_t flags;
    bool include_user_name;
    uint8_t rp_id_hash[32];
    uint8_t client_data_hash[32];
    uint8_t slots[PASSKEY_RK_MAX_SLOTS];
    int64_t last_ms;
};

struct passkey_authenticator {
    uint8_t master_key[PASSKEY_MASTER_KEY_LEN];
    uint8_t aaguid[16];
    bool master_key_ready;

    struct passkey_pin_state pin;
    uint8_t pin_boot_failures;
    bool pin_token_ready;
    uint8_t pin_token[PASSKEY_PIN_TOKEN_LEN];
    bool ecdh_ready;
    uint8_t ecdh_priv[32];
    uint8_t ecdh_pub_x[32];
    uint8_t ecdh_pub_y[32];

    struct passkey_rk_entry rk[PASSKEY_RK_MAX_SLOTS];
    struct passkey_next_assertion next_assert;

    struct passkey_ops ops;
};

/* FIDO BLE RX reassembly state */
enum fido_ble_rx_status {
    FIDO_BLE_RX_INCOMPLETE = 0,
    FIDO_BLE_RX_COMPLETE = 1,
    FIDO_BLE_RX_CANCEL = 2,
    FIDO_BLE_RX_ERROR = 3,
};

struct fido_ble_rx {
    bool active;
    uint8_t cmd;
    uint8_t expected_seq;
    uint16_t total_len;
    uint16_t received;
    uint8_t error_code;
    uint8_t buf[PASSKEY_MAX_MSG_SIZE];
};

struct fido_ble_tx {
    uint8_t cmd;
    const uint8_t *payload;
    size_t len;
    size_t offset;
    uint8_t seq;
    bool started;
};

void fido_ble_rx_reset(struct fido_ble_rx *rx);
enum fido_ble_rx_status fido_ble_rx_feed(struct fido_ble_rx *rx, const uint8_t *chunk,
                                         size_t chunk_len);

void fido_ble_tx_init(struct fido_ble_tx *tx, uint8_t cmd, const uint8_t *payload, size_t len);
size_t fido_ble_tx_next(struct fido_ble_tx *tx, uint8_t *out, size_t max_chunk);

size_t passkey_ecdsa_rs_to_der(const uint8_t rs[64], uint8_t out[72]);

void passkey_finish_reset(struct passkey_authenticator *auth, const uint8_t new_master[32]);

size_t passkey_ctap2_handle(struct passkey_authenticator *auth, const uint8_t *req, size_t req_len,
                            uint8_t *resp, size_t resp_cap);

#endif /* ZMK_PASSKEY_CTAP2_H_ */
