/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdio.h>
#include <string.h>
#include <zephyr/settings/settings.h>
#include "passkey_ctap2.h"

static void format_rk_key(uint8_t slot, char buf[16]) {
    snprintf(buf, 16, "passkey/rk/%02u", (unsigned int)slot);
}

/* The normal master record stays 32 bytes. A 33-byte record journals a
 * confirmed reset. NVS replaces a single value atomically, so a reboot sees
 * either the original master, the pending reset, or the completed reset. */
struct passkey_reset_record {
    uint8_t master[PASSKEY_MASTER_KEY_LEN];
    uint8_t pending;
};

static bool passkey_reset_commit(struct passkey_reset_record *record) {
    uint32_t zero = 0;
    if (settings_save_one("passkey/count", &zero, sizeof(zero)) ||
        settings_delete("passkey/pin")) {
        return false;
    }
    /* Always visit all slots, including those absent from the RAM cache. */
    for (uint8_t i = 0; i < PASSKEY_RK_MAX_SLOTS; i++) {
        char key[16];
        format_rk_key(i, key);
        if (settings_delete(key)) {
            return false;
        }
    }
    if (settings_save_one("passkey/master", record->master, sizeof(record->master))) {
        return false;
    }
    record->pending = 0;
    return true;
}

static bool passkey_reset_start(struct passkey_reset_record *record, const uint8_t master[32]) {
    struct passkey_reset_record next = {.pending = 1};
    memcpy(next.master, master, sizeof(next.master));
    if (settings_save_one("passkey/master", &next, sizeof(next))) {
        return false;
    }
    *record = next;
    return passkey_reset_commit(record);
}
