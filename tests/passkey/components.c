/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>

#include "passkey_presence.h"

static unsigned int operation, fail_at;
static uint32_t count, slots;
static bool pin;
static uint8_t persisted[33];
static size_t persisted_len;

static int settings_save_one(const char *key, const void *value, size_t len) {
    if (++operation == fail_at) {
        return -1;
    }
    if (!strcmp(key, "passkey/master")) {
        assert(len <= sizeof(persisted));
        memcpy(persisted, value, len);
        persisted_len = len;
    } else {
        assert(!strcmp(key, "passkey/count") && len == sizeof(count));
        memcpy(&count, value, len);
    }
    return 0;
}

static int settings_delete(const char *key) {
    if (++operation == fail_at) {
        return -1;
    }
    if (!strcmp(key, "passkey/pin")) {
        pin = false;
    } else {
        unsigned int slot;
        assert(sscanf(key, "passkey/rk/%u", &slot) == 1 && slot < 32);
        slots &= ~(UINT32_C(1) << slot);
    }
    return 0;
}

#include "passkey_storage.h"

static void test_storage(void) {
    const uint8_t next_master[32] = {42};
    for (fail_at = 1; fail_at <= 36; fail_at++) {
        struct passkey_reset_record record = {0};
        operation = 0;
        count = 10;
        pin = true;
        slots = UINT32_MAX;
        persisted_len = 32;
        memset(persisted, 0, sizeof(persisted));
        assert(!passkey_reset_start(&record, next_master));
        if (fail_at == 1) {
            assert(!record.pending && persisted_len == 32 && !persisted[0]);
            assert(count == 10 && pin && slots == UINT32_MAX);
            continue;
        }
        /* Simulate reboot at each failed operation, including the final commit. */
        assert(record.pending && persisted_len == sizeof(record));
        memset(&record, 0, sizeof(record));
        memcpy(&record, persisted, persisted_len);
        assert(record.pending && passkey_reset_commit(&record));
        assert(!record.pending && !count && !pin && !slots);
        assert(persisted_len == 32 && !memcmp(persisted, next_master, 32));
    }
}

static void test_presence(void) {
    struct passkey_presence p = {0};
    presence_begin(&p);
    p.cancelled = true; /* CANCEL during parsing, before the prompt. */
    p.waiting = true;
    assert(!presence_key(&p, 5, true, 0));
    assert(presence_poll(&p, 0) == PASSKEY_UP_CANCELLED);

    presence_begin(&p);
    p.waiting = p.reset = true;
    assert(!presence_key(&p, 5, true, 0));
    assert(!presence_key(&p, 5, false, 1));
    assert(presence_key(&p, 36, true, 10));
    assert(presence_poll(&p, 4000) == PASSKEY_UP_TIMEOUT);
    assert(presence_key(&p, 37, true, 4000));
    assert(presence_key(&p, 36, false, 5000));
    assert(presence_key(&p, 36, true, 6000));
    assert(presence_poll(&p, 8999) == PASSKEY_UP_TIMEOUT);
    assert(presence_poll(&p, 9000) == PASSKEY_UP_CONFIRMED);
    p.cancelled = true;
    assert(presence_poll(&p, 9000) == PASSKEY_UP_CANCELLED);

    presence_begin(&p);
    p.waiting = true;
    assert(presence_key(&p, 36, false, 9100));
    assert(presence_key(&p, 37, false, 9200));
    assert(presence_poll(&p, 9200) == PASSKEY_UP_TIMEOUT);
    assert(presence_key(&p, 5, true, 9300));
    assert(presence_poll(&p, 9300) == PASSKEY_UP_CONFIRMED);
    assert(presence_key(&p, 5, false, 9400));
}

struct bt_data {
    uint8_t type, data_len;
    const uint8_t *data;
};
#define BT_DATA_UUID16_SOME 2
#define BT_UUID_HIDS_VAL 0x1812
#define BT_UUID_BAS_VAL 0x180f
#define BT_UUID_16_ENCODE(x) ((x) & 255), ((x) >> 8)
#include "passkey_advertising.h"

static void test_advertising(void) {
    struct bt_data ad[] = {{.type = 0x19}, {.type = 1}, {.type = BT_DATA_UUID16_SOME}};
    const uint8_t expected[] = {0x12, 0x18, 0x0f, 0x18, 0xfd, 0xff};
    for (int i = 0; i < 2; i++) {
        assert(passkey_advertising(ad, 3) == ad);
        assert(!ad[0].data && !ad[1].data);
        assert(ad[2].data_len == sizeof(expected));
        assert(!memcmp(ad[2].data, expected, sizeof(expected)));
    }
}

int main(void) {
    test_storage();
    test_presence();
    test_advertising();
    return 0;
}
