/*
 * Minimal deterministic CBOR encoder and decoder for CTAP2 passkey POC.
 * Pure C, zero dynamic allocation, strict bounds checks.
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef ZMK_PASSKEY_CBOR_H_
#define ZMK_PASSKEY_CBOR_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum cbor_major {
    CBOR_UINT = 0,
    CBOR_NEGINT = 1,
    CBOR_BSTR = 2,
    CBOR_TSTR = 3,
    CBOR_ARRAY = 4,
    CBOR_MAP = 5,
    CBOR_TAG = 6,
    CBOR_SIMPLE = 7,
};

struct cbor_writer {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool error;
};

struct cbor_reader {
    const uint8_t *buf;
    size_t len;
    size_t pos;
};

static inline void cbor_writer_init(struct cbor_writer *w, uint8_t *buf, size_t cap) {
    w->buf = buf;
    w->cap = cap;
    w->len = 0;
    w->error = false;
}

static inline void cbor_reader_init(struct cbor_reader *r, const uint8_t *buf, size_t len) {
    r->buf = buf;
    r->len = len;
    r->pos = 0;
}

/* Encoder */
void cbor_put_uint(struct cbor_writer *w, uint64_t val);
void cbor_put_int(struct cbor_writer *w, int64_t val);
void cbor_put_bstr(struct cbor_writer *w, const uint8_t *data, size_t len);
void cbor_put_tstr(struct cbor_writer *w, const char *str);
void cbor_put_array(struct cbor_writer *w, size_t count);
void cbor_put_map(struct cbor_writer *w, size_t pairs);
void cbor_put_bool(struct cbor_writer *w, bool val);

/* Decoder */
bool cbor_peek_major(const struct cbor_reader *r, uint8_t *major);
bool cbor_get_head(struct cbor_reader *r, uint8_t *major, uint64_t *val);
bool cbor_get_uint(struct cbor_reader *r, uint64_t *val);
bool cbor_get_int(struct cbor_reader *r, int64_t *val);
bool cbor_get_bstr(struct cbor_reader *r, const uint8_t **data, size_t *len);
bool cbor_get_tstr(struct cbor_reader *r, const char **data, size_t *len);
bool cbor_get_array(struct cbor_reader *r, size_t *count);
bool cbor_get_map(struct cbor_reader *r, size_t *pairs);
bool cbor_get_bool(struct cbor_reader *r, bool *val);
bool cbor_skip_value(struct cbor_reader *r, int max_depth);

#endif /* ZMK_PASSKEY_CBOR_H_ */
