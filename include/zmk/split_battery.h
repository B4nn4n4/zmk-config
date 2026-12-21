/* SPDX-License-Identifier: MIT */

#pragma once

#include <stdbool.h>
#include <stdint.h>

struct zmk_split_battery_state {
    uint8_t level;
    /* Managed Hatsu reports charger phase. Other peripherals infer wired power. */
    bool charging;
    bool qi;
};

/* Private session handshake protocol, not a user-bindable key behavior. */
#define ZMK_SPLIT_BATTERY_SESSION_MAGIC 0x534241A1U

#ifdef CONFIG_HATSU_QI_AUTO_CHARGE
/* A separate sbat command keeps the original session handshake compatible. */
#define HATSU_SPLIT_LIMIT_MAGIC 0x484C3800U
#ifdef CONFIG_BOARD_HATSU_RIGHT_NRF52840_ZMK
bool hatsu_split_set_limit(uint32_t nonce, uint8_t policy);
#endif
#endif

/* Peripheral: accept a nonzero challenge and schedule an echo. Central: no-op. */
void zmk_split_battery_set_session(uint32_t nonce);

/* Central only: false until a valid, fresh sample arrives from the connected peer. */
bool zmk_split_battery_get_peer(struct zmk_split_battery_state *state);
