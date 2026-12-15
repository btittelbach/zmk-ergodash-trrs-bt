/*
 * Copyright (c) 2025 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/event_manager.h>
#include <zmk/split/central.h>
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

#define SYNC_INTERVAL K_MSEC(CONFIG_ZMK_SPLIT_LIGHTING_SYNC_INTERVAL)
// Give settings and USB detection a moment to settle after boot
#define SYNC_STARTUP_DELAY K_MSEC(300)
// After the first sync, wait this long for the peripherals' replies before deciding on the lighting
#define SYNC_FIRST_REPLY_DELAY K_MSEC(200)
// A connected peripheral answers every sync with its USB power state. Missing a few of those
// answers means the split cable is unplugged (or the peripheral is off/asleep).
#define PERIPHERAL_POWER_TIMEOUT_MS (3 * CONFIG_ZMK_SPLIT_LIGHTING_SYNC_INTERVAL + 500)

static void sync_work_cb(struct k_work *work);

static K_WORK_DELAYABLE_DEFINE(sync_work, sync_work_cb);

#if IS_ENABLED(CONFIG_ZMK_SPLIT_LIGHTING_AUTO_USB)

struct peripheral_power {
    bool seen;
    bool powered;
    int64_t last_report;
};

static struct peripheral_power peripheral_power[ZMK_SPLIT_CENTRAL_PERIPHERAL_COUNT];

// -1: not applied yet, 0: battery, 1: USB powered
static int8_t applied_power = -1;

// The only way to know the split cable is plugged in: the peripheral keeps answering
static bool peripheral_is_connected(uint8_t source) {
    if (source >= ARRAY_SIZE(peripheral_power)) {
        return false;
    }

    return peripheral_power[source].seen &&
           (k_uptime_get() - peripheral_power[source].last_report) < PERIPHERAL_POWER_TIMEOUT_MS;
}

static bool peripheral_is_powered(uint8_t source) {
    return peripheral_is_connected(source) && peripheral_power[source].powered;
}

static bool any_peripheral_connected(void) {
    for (uint8_t i = 0; i < ARRAY_SIZE(peripheral_power); i++) {
        if (peripheral_is_connected(i)) {
            return true;
        }
    }

    return false;
}

bool zmk_split_lighting_sync_other_half_usb_powered(void) {
    for (uint8_t i = 0; i < ARRAY_SIZE(peripheral_power); i++) {
        if (peripheral_is_powered(i)) {
            return true;
        }
    }

    return false;
}

static bool any_half_powered(void) {
#if IS_ENABLED(CONFIG_USB_DEVICE_STACK)
    if (zmk_usb_is_powered()) {
        return true;
    }
#endif

    return zmk_split_lighting_sync_other_half_usb_powered();
}

// Lighting is only wanted with the halves wired together and USB power on at least one of them
static bool lighting_wanted(void) { return any_peripheral_connected() && any_half_powered(); }

static void apply_power_source(void) {
    bool powered = lighting_wanted();

    if (applied_power == (powered ? 1 : 0)) {
        return;
    }

    applied_power = powered ? 1 : 0;
    LOG_DBG("Wired split with USB power: %s, turning lighting %s", powered ? "yes" : "no",
            powered ? "on" : "off");

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    bool rgb_on;
    if (zmk_rgb_underglow_get_state(&rgb_on) == 0 && rgb_on != powered) {
        if (powered) {
            zmk_rgb_underglow_on();
        } else {
            zmk_rgb_underglow_off();
        }
    }
#endif

#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
    if (zmk_backlight_is_on() != powered) {
        if (powered) {
            zmk_backlight_on();
        } else {
            zmk_backlight_off();
        }
    }
#endif
}

void zmk_split_lighting_sync_peripheral_usb_power(uint8_t source, bool powered) {
    if (source >= ARRAY_SIZE(peripheral_power)) {
        return;
    }

    bool wanted_before = lighting_wanted();

    peripheral_power[source].seen = true;
    peripheral_power[source].powered = powered;
    peripheral_power[source].last_report = k_uptime_get();

    if (applied_power >= 0 && wanted_before != lighting_wanted()) {
        k_work_reschedule(&sync_work, K_NO_WAIT);
    }
}

#else

void zmk_split_lighting_sync_peripheral_usb_power(uint8_t source, bool powered) {}

#endif // IS_ENABLED(CONFIG_ZMK_SPLIT_LIGHTING_AUTO_USB)

static void send_state(void) {
    struct zmk_split_transport_central_command cmd = {
        .type = ZMK_SPLIT_TRANSPORT_CENTRAL_CMD_TYPE_SET_LIGHTING_STATE,
    };

#if IS_ENABLED(CONFIG_ZMK_BACKLIGHT)
    cmd.data.set_lighting_state.flags |= ZMK_SPLIT_LIGHTING_FLAG_BL_VALID;
    if (zmk_backlight_is_on()) {
        cmd.data.set_lighting_state.flags |= ZMK_SPLIT_LIGHTING_FLAG_BL_ON;
    }
    cmd.data.set_lighting_state.bl_brightness = zmk_backlight_get_stored_brt();
#endif

#if IS_ENABLED(CONFIG_ZMK_RGB_UNDERGLOW)
    struct zmk_rgb_underglow_snapshot rgb;
    if (zmk_rgb_underglow_get_snapshot(&rgb) == 0) {
        cmd.data.set_lighting_state.flags |= ZMK_SPLIT_LIGHTING_FLAG_RGB_VALID;
        if (rgb.on) {
            cmd.data.set_lighting_state.flags |= ZMK_SPLIT_LIGHTING_FLAG_RGB_ON;
        }
        cmd.data.set_lighting_state.rgb_hue = rgb.color.h;
        cmd.data.set_lighting_state.rgb_sat = rgb.color.s;
        cmd.data.set_lighting_state.rgb_brt = rgb.color.b;
        cmd.data.set_lighting_state.rgb_effect = rgb.current_effect;
        cmd.data.set_lighting_state.rgb_speed = rgb.animation_speed;
    }
#endif

    uint8_t sources[ZMK_SPLIT_CENTRAL_PERIPHERAL_COUNT];
    int count = zmk_split_central_get_available_source_ids(sources);

    for (int i = 0; i < count; i++) {
        struct zmk_split_transport_central_command source_cmd = cmd;

#if IS_ENABLED(CONFIG_ZMK_SPLIT_LIGHTING_AUTO_USB)
        if (peripheral_is_powered(sources[i])) {
            source_cmd.data.set_lighting_state.flags |=
                ZMK_SPLIT_LIGHTING_FLAG_PERIPHERAL_USB_POWERED;
        }
        if (any_half_powered()) {
            source_cmd.data.set_lighting_state.flags |= ZMK_SPLIT_LIGHTING_FLAG_ANY_USB_POWERED;
        }
#endif

        int err = zmk_split_central_send_command(sources[i], source_cmd);
        if (err < 0) {
            LOG_DBG("Failed to send lighting state to peripheral %d (%d)", sources[i], err);
        }
    }
}

static void sync_work_cb(struct k_work *work) {
#if IS_ENABLED(CONFIG_ZMK_SPLIT_LIGHTING_AUTO_USB)
    static bool first_sync_sent;

    if (!first_sync_sent) {
        // Find out whether a peripheral is connected before touching the lighting
        first_sync_sent = true;
        send_state();
        k_work_reschedule(&sync_work, SYNC_FIRST_REPLY_DELAY);
        return;
    }

    apply_power_source();
#endif

    send_state();

    k_work_reschedule(&sync_work, SYNC_INTERVAL);
}

#if IS_ENABLED(CONFIG_ZMK_SPLIT_LIGHTING_AUTO_USB) && IS_ENABLED(CONFIG_USB_DEVICE_STACK)

static int lighting_sync_listener(const zmk_event_t *eh) {
    if (as_zmk_usb_conn_state_changed(eh) && applied_power >= 0) {
        k_work_reschedule(&sync_work, K_NO_WAIT);
    }

    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(split_lighting_sync, lighting_sync_listener);
ZMK_SUBSCRIPTION(split_lighting_sync, zmk_usb_conn_state_changed);

#endif

static int lighting_sync_init(void) {
    k_work_schedule(&sync_work, SYNC_STARTUP_DELAY);
    return 0;
}

SYS_INIT(lighting_sync_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
