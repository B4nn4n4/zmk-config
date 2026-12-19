/*
 * Report USB charge state to the BLE host through the standard BAS 1.1
 * "Battery Level Status" characteristic (0x2BED), which carries a charge-state
 * field that plain BAS 1.0 (0x2A19, level only) does not.
 *
 * Zephyr implements the characteristic. This module populates wired power from
 * ZMK's USB connection state and uses the managed Hatsu charger phase when
 * available, falling back to USB power on other builds.
 *
 * Central half only — see README. The separate split telemetry channel
 * supplies the peripheral state to the USB HID battery interface.
 * BLE Battery Level Status always describes the central.
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zephyr/bluetooth/services/bas.h>

#include <zmk/event_manager.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/usb.h>
#include <zmk/workqueue.h>
#ifdef CONFIG_HATSU_USB_CHARGER
#include <zmk/hatsu_charger.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static void charge_state_update(struct k_work *work) {
    const bool powered = zmk_usb_is_powered();

    LOG_DBG("charge state: wired power %s", powered ? "connected" : "disconnected");

    bt_bas_bls_set_battery_present(BT_BAS_BLS_BATTERY_PRESENT);

    /*
     * Managed Hatsu can infer a Qi source. Its diagnostic control exposes
     * that inference separately. Keep the standard wireless source UNKNOWN
     * across boards, including those with only wired power sensing.
     */
    bt_bas_bls_set_wireless_external_power_source(BT_BAS_BLS_WIRELESS_POWER_UNKNOWN);

    bt_bas_bls_set_wired_external_power_source(powered ? BT_BAS_BLS_WIRED_POWER_CONNECTED
                                                       : BT_BAS_BLS_WIRED_POWER_NOT_CONNECTED);

#ifdef CONFIG_HATSU_USB_CHARGER
    bt_bas_bls_set_battery_charge_state(
        hatsu_charge_active() ? BT_BAS_BLS_CHARGE_STATE_CHARGING
                              : (powered ? BT_BAS_BLS_CHARGE_STATE_DISCHARGING_INACTIVE
                                         : BT_BAS_BLS_CHARGE_STATE_DISCHARGING_ACTIVE));
#else
    bt_bas_bls_set_battery_charge_state(powered ? BT_BAS_BLS_CHARGE_STATE_CHARGING
                                                : BT_BAS_BLS_CHARGE_STATE_DISCHARGING_ACTIVE);
#endif
}

K_WORK_DEFINE(charge_state_work, charge_state_update);

static int charge_state_listener(const zmk_event_t *eh) {
    k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &charge_state_work);
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(charge_state, charge_state_listener);
ZMK_SUBSCRIPTION(charge_state, zmk_usb_conn_state_changed);
#ifdef CONFIG_HATSU_USB_CHARGER
ZMK_SUBSCRIPTION(charge_state, hatsu_charge_changed);
#endif

static int charge_state_init(void) {
    return k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &charge_state_work);
}

/*
 * Zephyr's bas_init() calls bt_bas_bls_init(), which zeroes the whole
 * power-state bitfield, and it runs at this same level and priority -- so this
 * init only QUEUES the update. The work item runs once the kernel starts
 * processing workqueues, i.e. after every SYS_INIT has returned, which is why
 * it can't be clobbered. Do not try to order around bas_init() with a priority
 * expression: SYS_INIT stringifies prio into a linker section name and rejects
 * arithmetic (init.h), so `CONFIG_APPLICATION_INIT_PRIORITY + 1` fails the link
 * with "Undefined initialization levels used."
 */
SYS_INIT(charge_state_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
