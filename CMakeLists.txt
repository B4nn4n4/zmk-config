zephyr_include_directories(include)

add_subdirectory(drivers)

target_sources_ifdef(CONFIG_ZMK_BACKLIGHT_MAP app PRIVATE src/backlight.c)
target_sources_ifdef(CONFIG_ZMK_BACKLIGHT_MAP app PRIVATE src/behaviors/behavior_backlight.c)
target_sources_ifdef(CONFIG_DT_HAS_HATSU_BEHAVIOR_BOOTLOADER_ENABLED app PRIVATE src/behaviors/behavior_bootloader.c)
target_sources_ifdef(CONFIG_ZMK_BATTERY_INDICATOR app PRIVATE src/battery_indicator.c)
target_sources_ifdef(CONFIG_ZMK_BATTERY_INDICATOR app PRIVATE src/behaviors/behavior_battery_indicator.c)
target_sources_ifdef(CONFIG_ZMK_BATTERY_INDICATOR app PRIVATE src/behaviors/behavior_layer_color.c)
target_sources_ifdef(CONFIG_ZMK_BOOT_MAGIC_KEY app PRIVATE src/boot_magic_key.c)
target_sources_ifdef(CONFIG_ZMK_CHARGE_STATE_REPORTING app PRIVATE src/charge_state.c)
target_sources_ifdef(CONFIG_HATSU_BLE_VOLTAGE_DEBUG app PRIVATE src/hatsu_ble_voltage.c)
target_sources_ifdef(CONFIG_HATSU_USB_CHARGER app PRIVATE src/hatsu_charger.c)
target_sources_ifdef(CONFIG_HATSU_QI_AUTO_CHARGE app PRIVATE src/hatsu_charge_limit.c)
target_sources_ifdef(CONFIG_HATSU_QI_PIN_TRACE app PRIVATE src/hatsu_qi_trace.c)
# Input-split references this virtual device even when BLE telemetry is disabled.
target_sources_ifdef(CONFIG_DT_HAS_ZMK_SPLIT_BATTERY_SOURCE_ENABLED app PRIVATE src/split_battery.c)
target_sources_ifdef(CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY app PRIVATE src/behaviors/behavior_split_battery.c)
target_sources_ifdef(CONFIG_ZMK_USB_BATTERY_REPORTING app PRIVATE src/usb_battery.c)
target_sources_ifdef(CONFIG_ZMK_PASSKEY_BLE app PRIVATE
  src/passkey_cbor.c
  src/passkey_ctap2.c
  src/passkey_ble.c
)

if(CONFIG_HATSU_QI_AUTO_CHARGE AND CONFIG_ZMK_SLEEP)
  # Only the inactivity poweroff guard should see Qi as external power.
  # Never change USB enumeration, endpoint selection or USB reporting.
  set(activity_source "${APPLICATION_SOURCE_DIR}/src/activity.c")
  file(STRINGS "${activity_source}" power_checks REGEX "zmk_usb_is_powered")
  list(LENGTH power_checks power_check_count)
  file(STRINGS "${activity_source}" sleep_check REGEX "inactive_time > MAX_SLEEP_MS && !is_usb_power_present[(][)]")
  if(NOT power_check_count EQUAL 1 OR NOT power_checks MATCHES "return zmk_usb_is_powered[(][)]" OR NOT sleep_check)
    message(FATAL_ERROR "ZMK sleep guard changed. Review Hatsu Qi sleep handling.")
  endif()
  if(CONFIG_HATSU_QI_WAKE)
    file(STRINGS "${activity_source}" poweroff_calls REGEX "sys_poweroff[(][)]")
    list(LENGTH poweroff_calls poweroff_count)
    if(NOT poweroff_count EQUAL 1)
      message(FATAL_ERROR "ZMK poweroff changed. Review Hatsu P0.04 wake setup.")
    endif()
  endif()
  set_property(SOURCE "${activity_source}" TARGET_DIRECTORY app APPEND PROPERTY
               COMPILE_OPTIONS "-include${CMAKE_CURRENT_SOURCE_DIR}/src/hatsu_qi_activity.h")
endif()

if(CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY AND NOT CONFIG_ZMK_POINTING)
  # ZMK normally adds this source through its pointing subdirectory. Only
  # the split transport is needed to carry battery events on Hatsu and Zen.
  target_sources(app PRIVATE "${APPLICATION_SOURCE_DIR}/src/pointing/input_split.c")
elseif(CONFIG_ZMK_SPLIT_BATTERY_TELEMETRY)
  # Only filter ZMK's activity observer. The input-split transport and ordinary
  # input consumers must continue to receive the original events.
  set(activity_source "${APPLICATION_SOURCE_DIR}/src/activity.c")
  file(STRINGS "${activity_source}" activity_callback
       REGEX "INPUT_CALLBACK_DEFINE\\(NULL, activity_input_listener, NULL\\)")
  if(NOT activity_callback)
    message(FATAL_ERROR "ZMK activity listener changed. Check the split battery activity filter.")
  endif()
  set_property(SOURCE "${activity_source}" TARGET_DIRECTORY app APPEND PROPERTY
               COMPILE_OPTIONS "-include${CMAKE_CURRENT_SOURCE_DIR}/src/split_battery_activity.h")
endif()

if(CONFIG_ZMK_PASSKEY_BLE)
  set(ble_source "${APPLICATION_SOURCE_DIR}/src/ble.c")
  file(STRINGS "${ble_source}" advertised_uuids REGEX "BT_UUID_16_ENCODE")
  list(LENGTH advertised_uuids uuid_lines)
  if(NOT uuid_lines EQUAL 2 OR NOT advertised_uuids MATCHES "BT_DATA_UUID16_SOME.*BT_UUID_HIDS_VAL.*BT_UUID_BAS_VAL")
    message(FATAL_ERROR "ZMK advertising changed. Review the Hatsu FIDO UUID list.")
  endif()
  set_property(SOURCE "${ble_source}" TARGET_DIRECTORY app APPEND PROPERTY
               COMPILE_OPTIONS "-include${CMAKE_CURRENT_SOURCE_DIR}/src/passkey_advertising.h")
endif()
