/*
 * Copyright (c) 2025 The ZMK Contributors
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>
#include <zephyr/types.h>

#include <zmk/split/transport/types.h>

/**
 * Central: note the USB power state reported by a peripheral.
 */
void zmk_split_lighting_sync_peripheral_usb_power(uint8_t source, bool powered);

/**
 * Both roles: true if another half of the split is known to have USB power,
 * which then also powers this half through the split cable.
 */
bool zmk_split_lighting_sync_other_half_usb_powered(void);

/**
 * Peripheral: adopt the lighting state sent by the central in a
 * ZMK_SPLIT_TRANSPORT_CENTRAL_CMD_TYPE_SET_LIGHTING_STATE command.
 */
int zmk_split_lighting_sync_apply(const struct zmk_split_transport_central_command *cmd);
