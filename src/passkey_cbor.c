/*
 * Minimal deterministic CBOR encoder and decoder for CTAP2 passkey POC.
 *
 * SPDX-License-Identifier: MIT
 */

#include "passkey_cbor.h"

#include <string.h>

static void write_byte(struct cbor_writer *w, uint8_t b) {
    if (w->error || w->len >= w->cap) {
        w->error = true;
        return;
    }
    w->buf[w->len++] = b;
}

static void write_bytes(struct cbor_writer *w, const void *src, size_t len) {
    if (w->error || len > w->cap - w->len) {
        w->error = true;
        return;
    }
    if (len > 0) {
        memcpy(w->buf + w->len, src, len);
        w->len += len;
    }
}

static void write_head(struct cbor_writer *w, uint8_t major, uint64_t val) {
    uint8_t prefix = (uint8_t)(major << 5);
    if (val < 24) {
        write_byte(w, prefix | (uint8_t)val);
    } else if (val <= 0xff) {
        write_byte(w, prefix | 24);
        write_byte(w, (uint8_t)val);
    } else if (val <= 0xffff) {
        write_byte(w, prefix | 25);
        write_byte(w, (uint8_t)(val >> 8));
        write_byte(w, (uint8_t)val);
    } else if (val <= 0xffffffffULL) {
        write_byte(w, prefix | 26);
        write_byte(w, (uint8_t)(val >> 24));
        write_byte(w, (uint8_t)(val >> 16));
        write_byte(w, (uint8_t)(val >> 8));
        write_byte(w, (uint8_t)val);
    } else {
        write_byte(w, prefix | 27);
        for (int shift = 56; shift >= 0; shift -= 8) {
            write_byte(w, (uint8_t)(val >> shift));
        }
    }
}

void cbor_put_uint(struct cbor_writer *w, uint64_t val) { write_head(w, CBOR_UINT, val); }

void cbor_put_int(struct cbor_writer *w, int64_t val) {
    if (val >= 0) {
        write_head(w, CBOR_UINT, (uint64_t)val);
    } else {
        write_head(w, CBOR_NEGINT, (uint64_t)(-1 - val));
    }
}

void cbor_put_bstr(struct cbor_writer *w, const uint8_t *data, size_t len) {
    write_head(w, CBOR_BSTR, len);
    write_bytes(w, data, len);
}

void cbor_put_tstr(struct cbor_writer *w, const char *str) {
    size_t len = strlen(str);
    write_head(w, CBOR_TSTR, len);
    write_bytes(w, str, len);
}

void cbor_put_array(struct cbor_writer *w, size_t count) { write_head(w, CBOR_ARRAY, count); }

void cbor_put_map(struct cbor_writer *w, size_t pairs) { write_head(w, CBOR_MAP, pairs); }

void cbor_put_bool(struct cbor_writer *w, bool val) {
    write_byte(w, (uint8_t)((CBOR_SIMPLE << 5) | (val ? 21 : 20)));
}

bool cbor_peek_major(const struct cbor_reader *r, uint8_t *major) {
    if (r->pos >= r->len) {
        return false;
    }
    *major = r->buf[r->pos] >> 5;
    return true;
}

bool cbor_get_head(struct cbor_reader *r, uint8_t *major, uint64_t *val) {
    if (r->pos >= r->len) {
        return false;
    }
    uint8_t ib = r->buf[r->pos++];
    *major = ib >> 5;
    uint8_t ai = ib & 0x1f;
    if (ai < 24) {
        *val = ai;
        return true;
    }
    size_t extra = 0;
    if (ai == 24) {
        extra = 1;
    } else if (ai == 25) {
        extra = 2;
    } else if (ai == 26) {
        extra = 4;
    } else if (ai == 27) {
        extra = 8;
    } else {
        /* Indefinite lengths and reserved values are disallowed in CTAP2 CBOR. */
        return false;
    }
    if (extra > r->len - r->pos) {
        return false;
    }
    uint64_t out = 0;
    for (size_t i = 0; i < extra; i++) {
        out = (out << 8) | r->buf[r->pos++];
    }
    *val = out;
    return true;
}

bool cbor_get_uint(struct cbor_reader *r, uint64_t *val) {
    uint8_t major;
    return cbor_get_head(r, &major, val) && major == CBOR_UINT;
}

bool cbor_get_int(struct cbor_reader *r, int64_t *val) {
    uint8_t major;
    uint64_t raw;
    if (!cbor_get_head(r, &major, &raw)) {
        return false;
    }
    if (major == CBOR_UINT) {
        if (raw > INT64_MAX) {
            return false;
        }
        *val = (int64_t)raw;
        return true;
    }
    if (major == CBOR_NEGINT) {
        if (raw > (uint64_t)INT64_MAX) {
            return false;
        }
        *val = -1 - (int64_t)raw;
        return true;
    }
    return false;
}

bool cbor_get_bstr(struct cbor_reader *r, const uint8_t **data, size_t *len) {
    uint8_t major;
    uint64_t n;
    if (!cbor_get_head(r, &major, &n) || major != CBOR_BSTR || n > r->len - r->pos) {
        return false;
    }
    *data = r->buf + r->pos;
    *len = (size_t)n;
    r->pos += (size_t)n;
    return true;
}

bool cbor_get_tstr(struct cbor_reader *r, const char **data, size_t *len) {
    uint8_t major;
    uint64_t n;
    if (!cbor_get_head(r, &major, &n) || major != CBOR_TSTR || n > r->len - r->pos) {
        return false;
    }
    *data = (const char *)(r->buf + r->pos);
    *len = (size_t)n;
    r->pos += (size_t)n;
    return true;
}

bool cbor_get_array(struct cbor_reader *r, size_t *count) {
    uint8_t major;
    uint64_t n;
    if (!cbor_get_head(r, &major, &n) || major != CBOR_ARRAY || n > r->len - r->pos) {
        return false;
    }
    *count = (size_t)n;
    return true;
}

bool cbor_get_map(struct cbor_reader *r, size_t *pairs) {
    uint8_t major;
    uint64_t n;
    if (!cbor_get_head(r, &major, &n) || major != CBOR_MAP || n > (r->len - r->pos) / 2) {
        return false;
    }
    *pairs = (size_t)n;
    return true;
}

bool cbor_get_bool(struct cbor_reader *r, bool *val) {
    uint8_t major;
    uint64_t raw;
    if (!cbor_get_head(r, &major, &raw) || major != CBOR_SIMPLE) {
        return false;
    }
    if (raw == 20) {
        *val = false;
        return true;
    }
    if (raw == 21) {
        *val = true;
        return true;
    }
    return false;
}

bool cbor_skip_value(struct cbor_reader *r, int max_depth) {
    if (max_depth <= 0) {
        return false;
    }
    uint8_t major;
    uint64_t val;
    if (!cbor_get_head(r, &major, &val)) {
        return false;
    }
    switch (major) {
    case CBOR_UINT:
    case CBOR_NEGINT:
    case CBOR_SIMPLE:
        return true;
    case CBOR_BSTR:
    case CBOR_TSTR:
        if (val > r->len - r->pos) {
            return false;
        }
        r->pos += (size_t)val;
        return true;
    case CBOR_TAG:
        return cbor_skip_value(r, max_depth - 1);
    case CBOR_ARRAY:
        if (val > r->len - r->pos) {
            return false;
        }
        for (uint64_t i = 0; i < val; i++) {
            if (!cbor_skip_value(r, max_depth - 1)) {
                return false;
            }
        }
        return true;
    case CBOR_MAP:
        if (val > (r->len - r->pos) / 2) {
            return false;
        }
        for (uint64_t i = 0; i < val; i++) {
            if (!cbor_skip_value(r, max_depth - 1) || !cbor_skip_value(r, max_depth - 1)) {
                return false;
            }
        }
        return true;
    default:
        return false;
    }
}
