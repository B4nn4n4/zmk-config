/* SPDX-License-Identifier: MIT */
#pragma once

#include "passkey_ctap2.h"

/* Hatsu Left: two unused keys directly below the alpha rows. */
#define PASSKEY_RESET_FIRST 36
#define PASSKEY_RESET_SECOND 37
#define PASSKEY_RESET_HOLD_MS 3000

struct passkey_presence {
    bool waiting;
    bool reset;
    bool cancelled;
    bool confirmed;
    uint8_t chord;
    int64_t held_since;
    uint64_t consumed;
};

/* Called once at request admission. Releases from an earlier request still
 * belong to us, even after cancellation, timeout or a fast follow-up. */
static inline void presence_begin(struct passkey_presence *p) {
    *p = (struct passkey_presence){.consumed = p->consumed};
}

static inline bool presence_key(struct passkey_presence *p, uint32_t pos, bool down, int64_t now) {
    if (pos >= 64) {
        return false;
    }
    uint64_t bit = UINT64_C(1) << pos;
    uint8_t key = pos == PASSKEY_RESET_FIRST ? 1 : pos == PASSKEY_RESET_SECOND ? 2 : 0;
    if (p->consumed & bit) {
        if (!down) {
            p->consumed &= ~bit;
            p->chord &= ~key;
        }
        return true;
    }
    if (!down || !p->waiting || p->cancelled || p->confirmed || (p->reset && !key)) {
        return false;
    }
    p->consumed |= bit;
    if (!p->reset) {
        p->confirmed = true;
    } else {
        p->chord |= key;
        if (p->chord == 3) {
            p->held_since = now;
        }
    }
    return true;
}

static inline enum passkey_up_result presence_poll(struct passkey_presence *p, int64_t now) {
    if (p->cancelled) {
        return PASSKEY_UP_CANCELLED;
    }
    if (p->confirmed || (p->reset && p->chord == 3 && now - p->held_since >= PASSKEY_RESET_HOLD_MS)) {
        return PASSKEY_UP_CONFIRMED;
    }
    return PASSKEY_UP_TIMEOUT;
}
