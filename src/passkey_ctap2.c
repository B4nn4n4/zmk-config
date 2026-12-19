/*
 * Minimal CTAP2 authenticator core and FIDO BLE framing state machine.
 *
 * SPDX-License-Identifier: MIT
 */

#include "passkey_ctap2.h"
#include "passkey_cbor.h"

#include <string.h>

/* NIST P-256 curve order n */
static const uint8_t p256_order_n[32] = {
    0xff, 0xff, 0xff, 0xff, 0x00, 0x00, 0x00, 0x00,
    0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
    0xbc, 0xe6, 0xfa, 0xad, 0xa7, 0x17, 0x9e, 0x84,
    0xf3, 0xb9, 0xca, 0xc2, 0xfc, 0x63, 0x25, 0x51,
};

static bool ct_memeq(const uint8_t *a, const uint8_t *b, size_t len) {
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= a[i] ^ b[i];
    }
    return diff == 0;
}

static bool p256_scalar_valid(const uint8_t k[32]) {
    uint8_t nonzero = 0;
    for (size_t i = 0; i < 32; i++) {
        nonzero |= k[i];
    }
    if (!nonzero) {
        return false;
    }
    for (size_t i = 0; i < 32; i++) {
        if (k[i] < p256_order_n[i]) {
            return true;
        }
        if (k[i] > p256_order_n[i]) {
            return false;
        }
    }
    return false;
}

static bool hmac_sha256(const struct passkey_ops *ops, const uint8_t key[32], const uint8_t *msg,
                        size_t msg_len, uint8_t out[32]) {
    uint8_t inner[64 + 128];
    uint8_t outer[64 + 32];
    if (msg_len > 128) {
        return false;
    }
    memset(inner, 0x36, 64);
    memset(outer, 0x5c, 64);
    for (size_t i = 0; i < 32; i++) {
        inner[i] ^= key[i];
        outer[i] ^= key[i];
    }
    if (msg_len > 0) {
        memcpy(inner + 64, msg, msg_len);
    }
    if (!ops->sha256(ops->ctx, inner, 64 + msg_len, outer + 64)) {
        return false;
    }
    return ops->sha256(ops->ctx, outer, sizeof(outer), out);
}

static bool compute_cred_mac(const struct passkey_authenticator *auth, const uint8_t rp_id_hash[32],
                             const uint8_t nonce[PASSKEY_CRED_NONCE_LEN],
                             uint8_t mac[PASSKEY_CRED_MAC_LEN]) {
    static const char tag[] = "zmk-passkey-mac-v1";
    const size_t tag_len = sizeof(tag) - 1;
    uint8_t msg[sizeof(tag) - 1 + 32 + PASSKEY_CRED_NONCE_LEN];
    memcpy(msg, tag, tag_len);
    memcpy(msg + tag_len, rp_id_hash, 32);
    memcpy(msg + tag_len + 32, nonce, PASSKEY_CRED_NONCE_LEN);
    return hmac_sha256(&auth->ops, auth->master_key, msg, sizeof(msg), mac);
}

static bool derive_cred_privkey(const struct passkey_authenticator *auth,
                                const uint8_t rp_id_hash[32],
                                const uint8_t nonce[PASSKEY_CRED_NONCE_LEN], uint8_t priv[32]) {
    static const char tag[] = "zmk-passkey-key-v1";
    const size_t tag_len = sizeof(tag) - 1;
    uint8_t msg[sizeof(tag) - 1 + 32 + PASSKEY_CRED_NONCE_LEN + 1];
    memcpy(msg, tag, tag_len);
    memcpy(msg + tag_len, rp_id_hash, 32);
    memcpy(msg + tag_len + 32, nonce, PASSKEY_CRED_NONCE_LEN);

    for (uint8_t ctr = 0; ctr < 16; ctr++) {
        msg[sizeof(msg) - 1] = ctr;
        if (!hmac_sha256(&auth->ops, auth->master_key, msg, sizeof(msg), priv)) {
            return false;
        }
        if (p256_scalar_valid(priv)) {
            return true;
        }
    }
    return false;
}

static bool cred_id_matches(const struct passkey_authenticator *auth, const uint8_t rp_id_hash[32],
                            const uint8_t *cred_id, size_t cred_id_len) {
    if (cred_id_len != PASSKEY_CRED_ID_LEN) {
        return false;
    }
    uint8_t expected[PASSKEY_CRED_MAC_LEN];
    if (!compute_cred_mac(auth, rp_id_hash, cred_id, expected)) {
        return false;
    }
    return ct_memeq(expected, cred_id + PASSKEY_CRED_NONCE_LEN, PASSKEY_CRED_MAC_LEN);
}

void fido_ble_rx_reset(struct fido_ble_rx *rx) {
    rx->active = false;
    rx->cmd = 0;
    rx->expected_seq = 0;
    rx->total_len = 0;
    rx->received = 0;
    rx->error_code = 0;
}

enum fido_ble_rx_status fido_ble_rx_feed(struct fido_ble_rx *rx, const uint8_t *chunk,
                                         size_t chunk_len) {
    if (!chunk || chunk_len == 0) {
        rx->error_code = FIDO_BLE_ERR_INVALID_LEN;
        fido_ble_rx_reset(rx);
        return FIDO_BLE_RX_ERROR;
    }

    uint8_t head = chunk[0];
    if (head & 0x80) {
        if (head == FIDO_BLE_CMD_CANCEL) {
            fido_ble_rx_reset(rx);
            return FIDO_BLE_RX_CANCEL;
        }
        if (head != FIDO_BLE_CMD_PING && head != FIDO_BLE_CMD_MSG) {
            fido_ble_rx_reset(rx);
            rx->error_code = FIDO_BLE_ERR_INVALID_CMD;
            return FIDO_BLE_RX_ERROR;
        }
        if (chunk_len < 3) {
            fido_ble_rx_reset(rx);
            rx->error_code = FIDO_BLE_ERR_INVALID_LEN;
            return FIDO_BLE_RX_ERROR;
        }
        uint16_t total = (uint16_t)(((uint16_t)chunk[1] << 8) | chunk[2]);
        if (total > PASSKEY_MAX_MSG_SIZE) {
            fido_ble_rx_reset(rx);
            rx->error_code = FIDO_BLE_ERR_INVALID_LEN;
            return FIDO_BLE_RX_ERROR;
        }
        rx->active = true;
        rx->cmd = head;
        rx->expected_seq = 0;
        rx->total_len = total;
        rx->received = 0;
        rx->error_code = 0;

        size_t avail = chunk_len - 3;
        size_t take = avail < total ? avail : total;
        if (take > 0) {
            memcpy(rx->buf, chunk + 3, take);
            rx->received = (uint16_t)take;
        }
        if (rx->received >= rx->total_len) {
            rx->active = false;
            return FIDO_BLE_RX_COMPLETE;
        }
        return FIDO_BLE_RX_INCOMPLETE;
    }

    /* Continuation packet */
    if (!rx->active || head != rx->expected_seq) {
        fido_ble_rx_reset(rx);
        rx->error_code = FIDO_BLE_ERR_INVALID_SEQ;
        return FIDO_BLE_RX_ERROR;
    }
    rx->expected_seq++;

    size_t remaining = rx->total_len - rx->received;
    size_t avail = chunk_len - 1;
    size_t take = avail < remaining ? avail : remaining;
    if (take > 0) {
        memcpy(rx->buf + rx->received, chunk + 1, take);
        rx->received = (uint16_t)(rx->received + take);
    }
    if (rx->received >= rx->total_len) {
        rx->active = false;
        return FIDO_BLE_RX_COMPLETE;
    }
    return FIDO_BLE_RX_INCOMPLETE;
}

void fido_ble_tx_init(struct fido_ble_tx *tx, uint8_t cmd, const uint8_t *payload, size_t len) {
    tx->cmd = cmd;
    tx->payload = payload;
    tx->len = len;
    tx->offset = 0;
    tx->seq = 0;
    tx->started = false;
}

size_t fido_ble_tx_next(struct fido_ble_tx *tx, uint8_t *out, size_t max_chunk) {
    if (max_chunk < 3) {
        return 0;
    }
    if (!tx->started) {
        tx->started = true;
        out[0] = tx->cmd;
        out[1] = (uint8_t)(tx->len >> 8);
        out[2] = (uint8_t)(tx->len & 0xff);
        size_t cap = max_chunk - 3;
        size_t take = tx->len < cap ? tx->len : cap;
        if (take > 0) {
            memcpy(out + 3, tx->payload, take);
            tx->offset = take;
        }
        return 3 + take;
    }
    if (tx->offset >= tx->len) {
        return 0;
    }
    out[0] = tx->seq++;
    size_t cap = max_chunk - 1;
    size_t remaining = tx->len - tx->offset;
    size_t take = remaining < cap ? remaining : cap;
    memcpy(out + 1, tx->payload + tx->offset, take);
    tx->offset += take;
    return 1 + take;
}

static size_t der_encode_uint256(const uint8_t val[32], uint8_t *out) {
    size_t i = 0;
    while (i < 31 && val[i] == 0) {
        i++;
    }
    bool pad = (val[i] & 0x80) != 0;
    size_t n = 32 - i;
    out[0] = 0x02;
    out[1] = (uint8_t)(n + (pad ? 1 : 0));
    size_t pos = 2;
    if (pad) {
        out[pos++] = 0x00;
    }
    memcpy(out + pos, val + i, n);
    return pos + n;
}

size_t passkey_ecdsa_rs_to_der(const uint8_t rs[64], uint8_t out[72]) {
    uint8_t tmp[70];
    size_t r_len = der_encode_uint256(rs, tmp);
    size_t s_len = der_encode_uint256(rs + 32, tmp + r_len);
    size_t total = r_len + s_len;
    if (total > 70) {
        return 0;
    }
    out[0] = 0x30;
    out[1] = (uint8_t)total;
    memcpy(out + 2, tmp, total);
    return 2 + total;
}

static size_t write_status(uint8_t *resp, size_t resp_cap, uint8_t status) {
    if (resp_cap == 0) {
        return 0;
    }
    resp[0] = status;
    return 1;
}

static bool tstr_eq(const char *s, size_t len, const char *lit) {
    return len == strlen(lit) && memcmp(s, lit, len) == 0;
}

static size_t handle_get_info(const struct passkey_authenticator *auth, uint8_t *resp,
                              size_t resp_cap) {
    if (resp_cap < 2) {
        return 0;
    }
    resp[0] = CTAP1_ERR_SUCCESS;
    struct cbor_writer w;
    cbor_writer_init(&w, resp + 1, resp_cap - 1);

    cbor_put_map(&w, 4);
    /* 1: versions */
    cbor_put_uint(&w, 1);
    cbor_put_array(&w, 1);
    cbor_put_tstr(&w, "FIDO_2_0");
    /* 3: aaguid */
    cbor_put_uint(&w, 3);
    cbor_put_bstr(&w, auth->aaguid, sizeof(auth->aaguid));
    /* 4: options (canonical key order: "rk" < "up") */
    cbor_put_uint(&w, 4);
    cbor_put_map(&w, 2);
    cbor_put_tstr(&w, "rk");
    cbor_put_bool(&w, false);
    cbor_put_tstr(&w, "up");
    cbor_put_bool(&w, true);
    /* 5: maxMsgSize */
    cbor_put_uint(&w, 5);
    cbor_put_uint(&w, PASSKEY_MAX_MSG_SIZE);

    if (w.error) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }
    return 1 + w.len;
}

static bool parse_descriptor_id(struct cbor_reader *r, const uint8_t **id, size_t *id_len,
                                bool *is_public_key) {
    size_t pairs;
    if (!cbor_get_map(r, &pairs)) {
        return false;
    }
    *id = NULL;
    *id_len = 0;
    *is_public_key = false;
    for (size_t i = 0; i < pairs; i++) {
        const char *k;
        size_t klen;
        if (!cbor_get_tstr(r, &k, &klen)) {
            return false;
        }
        if (tstr_eq(k, klen, "id")) {
            if (!cbor_get_bstr(r, id, id_len)) {
                return false;
            }
        } else if (tstr_eq(k, klen, "type")) {
            const char *v;
            size_t vlen;
            if (!cbor_get_tstr(r, &v, &vlen)) {
                return false;
            }
            *is_public_key = tstr_eq(v, vlen, "public-key");
        } else if (!cbor_skip_value(r, 8)) {
            return false;
        }
    }
    return *id != NULL;
}

static uint8_t check_up(struct passkey_authenticator *auth) {
    if (!auth->ops.wait_user_presence) {
        return CTAP1_ERR_SUCCESS;
    }
    enum passkey_up_result up = auth->ops.wait_user_presence(auth->ops.ctx);
    if (up == PASSKEY_UP_CONFIRMED) {
        return CTAP1_ERR_SUCCESS;
    }
    if (up == PASSKEY_UP_CANCELLED) {
        return CTAP2_ERR_KEEPALIVE_CANCEL;
    }
    return CTAP2_ERR_USER_ACTION_TIMEOUT;
}

static size_t handle_make_credential(struct passkey_authenticator *auth, const uint8_t *cbor,
                                     size_t cbor_len, uint8_t *resp, size_t resp_cap) {
    struct cbor_reader r;
    cbor_reader_init(&r, cbor, cbor_len);
    size_t pairs;
    if (!cbor_get_map(&r, &pairs)) {
        return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
    }

    const uint8_t *client_data_hash = NULL;
    size_t client_data_hash_len = 0;
    const char *rp_id = NULL;
    size_t rp_id_len = 0;
    bool has_user = false;
    bool has_params = false;
    bool supports_es256 = false;
    bool opt_rk = false;
    bool opt_uv = false;
    bool has_opt_up = false;

    /* Save excludeList slice to check after rpIdHash is known */
    const uint8_t *exclude_start = NULL;
    size_t exclude_len = 0;

    for (size_t i = 0; i < pairs; i++) {
        uint64_t key;
        if (!cbor_get_uint(&r, &key)) {
            return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
        }
        switch (key) {
        case 1: /* clientDataHash */
            if (!cbor_get_bstr(&r, &client_data_hash, &client_data_hash_len)) {
                return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
            }
            break;
        case 2: { /* rp */
            size_t rp_pairs;
            if (!cbor_get_map(&r, &rp_pairs)) {
                return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
            }
            for (size_t j = 0; j < rp_pairs; j++) {
                const char *k;
                size_t klen;
                if (!cbor_get_tstr(&r, &k, &klen)) {
                    return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                }
                if (tstr_eq(k, klen, "id")) {
                    if (!cbor_get_tstr(&r, &rp_id, &rp_id_len)) {
                        return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                    }
                } else if (!cbor_skip_value(&r, 8)) {
                    return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
                }
            }
            break;
        }
        case 3: { /* user */
            size_t user_pairs;
            if (!cbor_get_map(&r, &user_pairs)) {
                return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
            }
            for (size_t j = 0; j < user_pairs; j++) {
                const char *k;
                size_t klen;
                if (!cbor_get_tstr(&r, &k, &klen)) {
                    return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                }
                if (tstr_eq(k, klen, "id")) {
                    const uint8_t *uid;
                    size_t uid_len;
                    if (!cbor_get_bstr(&r, &uid, &uid_len)) {
                        return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                    }
                    has_user = true;
                } else if (!cbor_skip_value(&r, 8)) {
                    return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
                }
            }
            break;
        }
        case 4: { /* pubKeyCredParams */
            size_t count;
            if (!cbor_get_array(&r, &count)) {
                return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
            }
            has_params = true;
            for (size_t j = 0; j < count; j++) {
                size_t mpairs;
                if (!cbor_get_map(&r, &mpairs)) {
                    return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                }
                bool is_pk = false;
                int64_t alg = 0;
                bool has_alg = false;
                for (size_t m = 0; m < mpairs; m++) {
                    const char *k;
                    size_t klen;
                    if (!cbor_get_tstr(&r, &k, &klen)) {
                        return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                    }
                    if (tstr_eq(k, klen, "type")) {
                        const char *v;
                        size_t vlen;
                        if (!cbor_get_tstr(&r, &v, &vlen)) {
                            return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                        }
                        is_pk = tstr_eq(v, vlen, "public-key");
                    } else if (tstr_eq(k, klen, "alg")) {
                        if (!cbor_get_int(&r, &alg)) {
                            return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                        }
                        has_alg = true;
                    } else if (!cbor_skip_value(&r, 8)) {
                        return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
                    }
                }
                if (is_pk && has_alg && alg == PASSKEY_COSE_ALG_ES256) {
                    supports_es256 = true;
                }
            }
            break;
        }
        case 5: { /* excludeList */
            size_t start_pos = r.pos;
            if (!cbor_skip_value(&r, 8)) {
                return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
            }
            exclude_start = r.buf + start_pos;
            exclude_len = r.pos - start_pos;
            break;
        }
        case 7: { /* options */
            size_t opairs;
            if (!cbor_get_map(&r, &opairs)) {
                return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
            }
            for (size_t j = 0; j < opairs; j++) {
                const char *k;
                size_t klen;
                bool v;
                if (!cbor_get_tstr(&r, &k, &klen) || !cbor_get_bool(&r, &v)) {
                    return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                }
                if (tstr_eq(k, klen, "rk")) {
                    opt_rk = v;
                } else if (tstr_eq(k, klen, "uv")) {
                    opt_uv = v;
                } else if (tstr_eq(k, klen, "up")) {
                    has_opt_up = true;
                }
            }
            break;
        }
        default:
            if (!cbor_skip_value(&r, 8)) {
                return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
            }
            break;
        }
    }

    if (!client_data_hash || client_data_hash_len != 32 || !rp_id || rp_id_len == 0 || !has_user ||
        !has_params) {
        return write_status(resp, resp_cap, CTAP2_ERR_MISSING_PARAMETER);
    }
    if (opt_rk || opt_uv || has_opt_up) {
        return write_status(resp, resp_cap, CTAP2_ERR_UNSUPPORTED_OPTION);
    }
    if (!supports_es256) {
        return write_status(resp, resp_cap, CTAP2_ERR_UNSUPPORTED_ALGORITHM);
    }

    uint8_t rp_id_hash[32];
    if (!auth->ops.sha256(auth->ops.ctx, (const uint8_t *)rp_id, rp_id_len, rp_id_hash)) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }

    bool excluded = false;
    if (exclude_start) {
        struct cbor_reader er;
        cbor_reader_init(&er, exclude_start, exclude_len);
        size_t count;
        if (!cbor_get_array(&er, &count)) {
            return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
        }
        for (size_t i = 0; i < count; i++) {
            const uint8_t *id;
            size_t id_len;
            bool is_pk;
            if (!parse_descriptor_id(&er, &id, &id_len, &is_pk)) {
                return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
            }
            if (is_pk && cred_id_matches(auth, rp_id_hash, id, id_len)) {
                excluded = true;
            }
        }
    }

    uint8_t up_status = check_up(auth);
    if (up_status != CTAP1_ERR_SUCCESS) {
        return write_status(resp, resp_cap, up_status);
    }
    if (excluded) {
        return write_status(resp, resp_cap, CTAP2_ERR_CREDENTIAL_EXCLUDED);
    }

    uint8_t cred_id[PASSKEY_CRED_ID_LEN];
    if (!auth->ops.random_bytes(auth->ops.ctx, cred_id, PASSKEY_CRED_NONCE_LEN) ||
        !compute_cred_mac(auth, rp_id_hash, cred_id, cred_id + PASSKEY_CRED_NONCE_LEN)) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }

    uint8_t priv[32], pub_x[32], pub_y[32];
    if (!derive_cred_privkey(auth, rp_id_hash, cred_id, priv) ||
        !auth->ops.p256_public_key(auth->ops.ctx, priv, pub_x, pub_y)) {
        memset(priv, 0, sizeof(priv));
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }

    /* Encode COSE_Key (canonical order: 1, 3, -1, -2, -3) */
    uint8_t cose_key[96];
    struct cbor_writer cw;
    cbor_writer_init(&cw, cose_key, sizeof(cose_key));
    cbor_put_map(&cw, 5);
    cbor_put_int(&cw, 1);
    cbor_put_int(&cw, 2); /* kty: EC2 */
    cbor_put_int(&cw, 3);
    cbor_put_int(&cw, PASSKEY_COSE_ALG_ES256); /* alg: ES256 (-7) */
    cbor_put_int(&cw, -1);
    cbor_put_int(&cw, 1); /* crv: P-256 */
    cbor_put_int(&cw, -2);
    cbor_put_bstr(&cw, pub_x, 32);
    cbor_put_int(&cw, -3);
    cbor_put_bstr(&cw, pub_y, 32);
    if (cw.error) {
        memset(priv, 0, sizeof(priv));
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }

    /* Build authData + clientDataHash in one contiguous buffer for hashing */
    uint32_t sign_count = auth->ops.next_sign_count ? auth->ops.next_sign_count(auth->ops.ctx) : 0;
    uint8_t sign_buf[37 + 16 + 2 + PASSKEY_CRED_ID_LEN + sizeof(cose_key) + 32];
    size_t ad_len = 0;
    memcpy(sign_buf + ad_len, rp_id_hash, 32);
    ad_len += 32;
    sign_buf[ad_len++] = 0x41; /* UP (0x01) | AT (0x40) */
    sign_buf[ad_len++] = (uint8_t)(sign_count >> 24);
    sign_buf[ad_len++] = (uint8_t)(sign_count >> 16);
    sign_buf[ad_len++] = (uint8_t)(sign_count >> 8);
    sign_buf[ad_len++] = (uint8_t)(sign_count);
    memcpy(sign_buf + ad_len, auth->aaguid, 16);
    ad_len += 16;
    sign_buf[ad_len++] = 0x00;
    sign_buf[ad_len++] = PASSKEY_CRED_ID_LEN;
    memcpy(sign_buf + ad_len, cred_id, PASSKEY_CRED_ID_LEN);
    ad_len += PASSKEY_CRED_ID_LEN;
    memcpy(sign_buf + ad_len, cose_key, cw.len);
    ad_len += cw.len;
    memcpy(sign_buf + ad_len, client_data_hash, 32);

    uint8_t sig_hash[32], sig_rs[64], sig_der[72];
    bool signed_ok = auth->ops.sha256(auth->ops.ctx, sign_buf, ad_len + 32, sig_hash) &&
                     auth->ops.p256_sign_hash(auth->ops.ctx, priv, sig_hash, sig_rs);
    memset(priv, 0, sizeof(priv));
    if (!signed_ok) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }
    size_t der_len = passkey_ecdsa_rs_to_der(sig_rs, sig_der);
    if (der_len == 0) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }

    resp[0] = CTAP1_ERR_SUCCESS;
    struct cbor_writer w;
    cbor_writer_init(&w, resp + 1, resp_cap - 1);
    cbor_put_map(&w, 3);
    cbor_put_uint(&w, 1);
    cbor_put_tstr(&w, "packed");
    cbor_put_uint(&w, 2);
    cbor_put_bstr(&w, sign_buf, ad_len);
    cbor_put_uint(&w, 3);
    cbor_put_map(&w, 2);
    cbor_put_tstr(&w, "alg");
    cbor_put_int(&w, PASSKEY_COSE_ALG_ES256);
    cbor_put_tstr(&w, "sig");
    cbor_put_bstr(&w, sig_der, der_len);

    if (w.error) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }
    return 1 + w.len;
}

static size_t handle_get_assertion(struct passkey_authenticator *auth, const uint8_t *cbor,
                                   size_t cbor_len, uint8_t *resp, size_t resp_cap) {
    struct cbor_reader r;
    cbor_reader_init(&r, cbor, cbor_len);
    size_t pairs;
    if (!cbor_get_map(&r, &pairs)) {
        return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
    }

    const char *rp_id = NULL;
    size_t rp_id_len = 0;
    const uint8_t *client_data_hash = NULL;
    size_t client_data_hash_len = 0;
    const uint8_t *allow_start = NULL;
    size_t allow_len = 0;
    bool opt_up = true;
    bool opt_uv = false;

    for (size_t i = 0; i < pairs; i++) {
        uint64_t key;
        if (!cbor_get_uint(&r, &key)) {
            return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
        }
        switch (key) {
        case 1: /* rpId */
            if (!cbor_get_tstr(&r, &rp_id, &rp_id_len)) {
                return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
            }
            break;
        case 2: /* clientDataHash */
            if (!cbor_get_bstr(&r, &client_data_hash, &client_data_hash_len)) {
                return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
            }
            break;
        case 3: { /* allowList */
            size_t start_pos = r.pos;
            if (!cbor_skip_value(&r, 8)) {
                return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
            }
            allow_start = r.buf + start_pos;
            allow_len = r.pos - start_pos;
            break;
        }
        case 5: { /* options */
            size_t opairs;
            if (!cbor_get_map(&r, &opairs)) {
                return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
            }
            for (size_t j = 0; j < opairs; j++) {
                const char *k;
                size_t klen;
                bool v;
                if (!cbor_get_tstr(&r, &k, &klen) || !cbor_get_bool(&r, &v)) {
                    return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
                }
                if (tstr_eq(k, klen, "up")) {
                    opt_up = v;
                } else if (tstr_eq(k, klen, "uv")) {
                    opt_uv = v;
                }
            }
            break;
        }
        default:
            if (!cbor_skip_value(&r, 8)) {
                return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
            }
            break;
        }
    }

    if (!rp_id || rp_id_len == 0 || !client_data_hash || client_data_hash_len != 32) {
        return write_status(resp, resp_cap, CTAP2_ERR_MISSING_PARAMETER);
    }
    if (opt_uv) {
        return write_status(resp, resp_cap, CTAP2_ERR_UNSUPPORTED_OPTION);
    }
    if (!allow_start) {
        return write_status(resp, resp_cap, CTAP2_ERR_NO_CREDENTIALS);
    }

    uint8_t rp_id_hash[32];
    if (!auth->ops.sha256(auth->ops.ctx, (const uint8_t *)rp_id, rp_id_len, rp_id_hash)) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }

    const uint8_t *matched_id = NULL;
    struct cbor_reader ar;
    cbor_reader_init(&ar, allow_start, allow_len);
    size_t count;
    if (!cbor_get_array(&ar, &count)) {
        return write_status(resp, resp_cap, CTAP2_ERR_CBOR_UNEXPECTED_TYPE);
    }
    for (size_t i = 0; i < count; i++) {
        const uint8_t *id;
        size_t id_len;
        bool is_pk;
        if (!parse_descriptor_id(&ar, &id, &id_len, &is_pk)) {
            return write_status(resp, resp_cap, CTAP2_ERR_INVALID_CBOR);
        }
        if (!matched_id && is_pk && cred_id_matches(auth, rp_id_hash, id, id_len)) {
            matched_id = id;
        }
    }

    if (!matched_id) {
        return write_status(resp, resp_cap, CTAP2_ERR_NO_CREDENTIALS);
    }

    if (opt_up) {
        uint8_t up_status = check_up(auth);
        if (up_status != CTAP1_ERR_SUCCESS) {
            return write_status(resp, resp_cap, up_status);
        }
    }

    uint8_t priv[32];
    if (!derive_cred_privkey(auth, rp_id_hash, matched_id, priv)) {
        memset(priv, 0, sizeof(priv));
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }

    uint32_t sign_count = auth->ops.next_sign_count ? auth->ops.next_sign_count(auth->ops.ctx) : 0;
    uint8_t sign_buf[37 + 32];
    memcpy(sign_buf, rp_id_hash, 32);
    sign_buf[32] = opt_up ? 0x01 : 0x00;
    sign_buf[33] = (uint8_t)(sign_count >> 24);
    sign_buf[34] = (uint8_t)(sign_count >> 16);
    sign_buf[35] = (uint8_t)(sign_count >> 8);
    sign_buf[36] = (uint8_t)(sign_count);
    memcpy(sign_buf + 37, client_data_hash, 32);

    uint8_t sig_hash[32], sig_rs[64], sig_der[72];
    bool signed_ok = auth->ops.sha256(auth->ops.ctx, sign_buf, sizeof(sign_buf), sig_hash) &&
                     auth->ops.p256_sign_hash(auth->ops.ctx, priv, sig_hash, sig_rs);
    memset(priv, 0, sizeof(priv));
    if (!signed_ok) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }
    size_t der_len = passkey_ecdsa_rs_to_der(sig_rs, sig_der);
    if (der_len == 0) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }

    resp[0] = CTAP1_ERR_SUCCESS;
    struct cbor_writer w;
    cbor_writer_init(&w, resp + 1, resp_cap - 1);
    cbor_put_map(&w, 3);
    cbor_put_uint(&w, 1);
    cbor_put_map(&w, 2);
    cbor_put_tstr(&w, "id");
    cbor_put_bstr(&w, matched_id, PASSKEY_CRED_ID_LEN);
    cbor_put_tstr(&w, "type");
    cbor_put_tstr(&w, "public-key");
    cbor_put_uint(&w, 2);
    cbor_put_bstr(&w, sign_buf, 37);
    cbor_put_uint(&w, 3);
    cbor_put_bstr(&w, sig_der, der_len);

    if (w.error) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }
    return 1 + w.len;
}

size_t passkey_ctap2_handle(struct passkey_authenticator *auth, const uint8_t *req, size_t req_len,
                            uint8_t *resp, size_t resp_cap) {
    if (!auth || !auth->master_key_ready || !req || req_len == 0) {
        return write_status(resp, resp_cap, CTAP1_ERR_OTHER);
    }
    uint8_t cmd = req[0];
    switch (cmd) {
    case CTAP2_CMD_GET_INFO:
        return handle_get_info(auth, resp, resp_cap);
    case CTAP2_CMD_MAKE_CREDENTIAL:
        return handle_make_credential(auth, req + 1, req_len - 1, resp, resp_cap);
    case CTAP2_CMD_GET_ASSERTION:
        return handle_get_assertion(auth, req + 1, req_len - 1, resp, resp_cap);
    default:
        return write_status(resp, resp_cap, CTAP1_ERR_INVALID_COMMAND);
    }
}
