/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>
#include "hatsu_charge_limit.h"

BUILD_ASSERT(IS_ENABLED(CONFIG_SETTINGS));

static const bool firmware_default = IS_ENABLED(CONFIG_HATSU_CHARGE_LIMIT_80);
enum storage_state { STORAGE_OK, LOAD_FAILED, WRITE_FAILED };
static atomic_t saved, pending, storage;

static bool enabled(enum hatsu_limit_policy policy) {
    return policy == LIMIT_DEFAULT ? firmware_default : policy == LIMIT_ON;
}

bool hatsu_limit_enabled(void) { return enabled(atomic_get(&saved)); }

bool hatsu_limit_get_saved(enum hatsu_limit_policy *policy) {
    if (atomic_get(&pending) || atomic_get(&storage) == LOAD_FAILED)
        return false;
    *policy = atomic_get(&saved);
    return true;
}

uint8_t hatsu_limit_status(void) {
    /* Read pending first. A cleared pending flag means the save result has
     * already been published. The host checks both effective and saved policy. */
    bool busy = atomic_get(&pending) != 0;
    enum hatsu_limit_policy policy = atomic_get(&saved);
    return enabled(policy) | (policy << 1) | (firmware_default << 3) | (busy << 4) |
           ((atomic_get(&storage) != STORAGE_OK) << 5);
}

static int load_limit(const char *name, size_t len, settings_read_cb read_cb, void *arg) {
    if (strcmp(name, "limit80") != 0)
        return -ENOENT;
    uint8_t value;
    if (len != sizeof(value) || read_cb(arg, &value, sizeof(value)) != sizeof(value) ||
        value > LIMIT_OFF) {
        atomic_set(&storage, LOAD_FAILED);
        return -EINVAL;
    }
    atomic_set(&saved, value);
    atomic_set(&storage, STORAGE_OK);
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(hatsu_charge, "hatsu", NULL, load_limit, NULL, NULL);

/* Keep flash operations out of the Bluetooth RX thread and charger worker.
 * The old policy remains in effect until the new one has been saved. */
static void save_limit(struct k_work *work) {
    uint8_t value = atomic_get(&pending) - 1;
    int rc = settings_save_one("hatsu/limit80", &value, sizeof(value));
    if (!rc) {
        atomic_set(&saved, value);
        atomic_set(&storage, STORAGE_OK);
    } else if (atomic_get(&storage) != LOAD_FAILED) {
        atomic_set(&storage, WRITE_FAILED);
    }
    atomic_set(&pending, 0);
}
K_WORK_DEFINE(limit_work, save_limit);

bool hatsu_limit_request(enum hatsu_limit_policy policy) {
    if ((unsigned int)policy > LIMIT_OFF || !atomic_cas(&pending, 0, policy + 1))
        return false;
    if (atomic_get(&saved) == (int)policy && atomic_get(&storage) == STORAGE_OK) {
        atomic_set(&pending, 0);
        return true;
    }
    if (k_work_submit(&limit_work) < 0) {
        atomic_set(&pending, 0);
        return false;
    }
    return true;
}
