/* SPDX-License-Identifier: MIT */
#pragma once

typedef int atomic_t;
#define atomic_get(x) (*(x))
static int atomic_set(atomic_t *v, int n) {
    int old = *v;
    *v = n;
    return old;
}
static bool atomic_cas(atomic_t *v, int old, int n) {
    if (*v != old)
        return false;
    *v = n;
    return true;
}

#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
#define CONFIG_SETTINGS 1
#ifndef CONFIG_HATSU_CHARGE_LIMIT_80
#define CONFIG_HATSU_CHARGE_LIMIT_80 0
#endif
#define SETTINGS_STATIC_HANDLER_DEFINE(...)
typedef int (*settings_read_cb)(void *, void *, size_t);
static uint8_t flash_policy;
static int save_error, queue_error;
#define k_work_submit(work) queue_error
static int settings_save_one(const char *name, const void *value, size_t len) {
    assert(!strcmp(name, "hatsu/limit80") && len == 1);
    if (!save_error)
        memcpy(&flash_policy, value, len);
    return save_error;
}
static int read_policy(void *arg, void *data, size_t len) {
    memcpy(data, &flash_policy, len);
    return len;
}
#endif
