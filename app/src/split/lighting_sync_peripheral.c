/*
 * Copyright (c) 2025 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/event_manager.h>
#include <zmk/split/peripheral.h>
#include <zmk/split/lighting_sync.h>

#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
#include <zmk/backlight.h>
#endif

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
#include <zmk/rgb_underglow.h>
#endif

#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
#include <zmk/usb.h>
#include <zmk/events/usb_conn_state_changed.h>
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#if IS_ENABLED(CONFIG_ZMK_SPLIT_LIGHTING_AUTO_USB)

#define SYNC_INTERVAL K_MSEC(CONFIG_ZMK_SPLIT_LIGHTING_SYNC_INTERVAL)
// Without a state sync from the central for this long, we are on our own
#define CENTRAL_TIMEOUT_MS (3 * CONFIG_ZMK_SPLIT_LIGHTING_SYNC_INTERVAL + 500)

// Starts out as boot time, which gives the central a moment to show up
static int64_t last_central_sync;

// Whether the central told us that some half has USB power
static bool keyboard_usb_powered;

// Whether we turned the lighting off on our own, because the central went missing
static bool standalone_applied;

static bool local_usb_powered(void) {
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
    return zmk_usb_is_powered();
#else
    return false;
#endif
}

static bool central_is_alive(void) {
    return (k_uptime_get() - last_central_sync) <= CENTRAL_TIMEOUT_MS;
}

bool zmk_split_lighting_sync_other_half_usb_powered(void) {
    return keyboard_usb_powered && !local_usb_powered() && central_is_alive();
}

static void report_usb_power(bool powered) {
    struct zmk_split_transport_peripheral_event ev = {
        .type = ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_USB_POWER_EVENT,
        .data = {.usb_power_event = {.powered = powered ? 1 : 0}},
    };

    zmk_split_peripheral_report_event(&ev);
}

// Lighting is only wanted with the halves wired together, so without a central it goes off,
// no matter what powers us.
static void apply_standalone(void) {
    if (standalone_applied) {
        return;
    }

    standalone_applied = true;
    LOG_DBG("No central on the split cable, turning lighting off");

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    bool rgb_on;
    if (zmk_rgb_underglow_get_state(&rgb_on) == 0 && rgb_on) {
        zmk_rgb_underglow_off();
    }
#endif

#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
    if (zmk_backlight_is_on()) {
        zmk_backlight_off();
    }
#endif
}

static void power_work_cb(struct k_work *work);

static K_WORK_DELAYABLE_DEFINE(power_work, power_work_cb);

static void power_work_cb(struct k_work *work) {
    if (!central_is_alive()) {
        apply_standalone();
    }

    k_work_reschedule(&power_work, SYNC_INTERVAL);
}

#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)

static int lighting_sync_listener(const zmk_event_t *eh) {
    if (as_zmk_usb_conn_state_changed(eh)) {
        report_usb_power(local_usb_powered());
    }

    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(split_lighting_sync, lighting_sync_listener);
ZMK_SUBSCRIPTION(split_lighting_sync, zmk_usb_conn_state_changed);

#endif // IS_ENABLED(CONFIG_USB_DEVICE_STACK)

static int lighting_sync_init(void) {
    last_central_sync = k_uptime_get();
    k_work_schedule(&power_work, SYNC_INTERVAL);
    return 0;
}

SYS_INIT(lighting_sync_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif // IS_ENABLED(CONFIG_ZMK_SPLIT_LIGHTING_AUTO_USB)

int zmk_split_lighting_sync_apply(const struct zmk_split_transport_central_command *cmd) {
    const uint8_t flags = cmd->data.set_lighting_state.flags;
    int ret = 0;

#if IS_ENABLED(CONFIG_ZMK_SPLIT_LIGHTING_AUTO_USB)
    last_central_sync = k_uptime_get();
    standalone_applied = false;
    keyboard_usb_powered = (flags & ZMK_SPLIT_LIGHTING_FLAG_ANY_USB_POWERED) != 0;

    // Answer every sync: this is how the central knows that the split cable is plugged in,
    // and whether we have USB power.
    report_usb_power(local_usb_powered());
#endif

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    if (flags & ZMK_SPLIT_LIGHTING_FLAG_RGB_VALID) {
        struct zmk_rgb_underglow_snapshot rgb = {
            .color =
                {
                    .h = cmd->data.set_lighting_state.rgb_hue,
                    .s = cmd->data.set_lighting_state.rgb_sat,
                    .b = cmd->data.set_lighting_state.rgb_brt,
                },
            .animation_speed = cmd->data.set_lighting_state.rgb_speed,
            .current_effect = cmd->data.set_lighting_state.rgb_effect,
            .on = (flags & ZMK_SPLIT_LIGHTING_FLAG_RGB_ON) != 0,
        };

        int err = zmk_rgb_underglow_apply_snapshot(&rgb);
        if (err < 0) {
            LOG_WRN("Failed to apply synced underglow state (%d)", err);
            ret = err;
        }
    }
#endif

#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
    if (flags & ZMK_SPLIT_LIGHTING_FLAG_BL_VALID) {
        int err = zmk_backlight_apply_state((flags & ZMK_SPLIT_LIGHTING_FLAG_BL_ON) != 0,
                                            cmd->data.set_lighting_state.bl_brightness);
        if (err < 0) {
            LOG_WRN("Failed to apply synced backlight state (%d)", err);
            ret = err;
        }
    }
#endif

    return ret;
}
