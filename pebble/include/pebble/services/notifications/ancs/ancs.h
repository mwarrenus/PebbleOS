/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <pbl/wire/wire.h>

#include <pebble/core/pebble_tasks.h>

//! @file
//! The session with the Apple Notification Center Service of the phone: it queues
//! the notifications the ANCS client reports, gets their attributes and hands them to the
//! notification services. Main only.

typedef enum {
  ANCSClientStateIdle = 0,
  ANCSClientStateRequestedNotification,
  ANCSClientStatePerformingAction,
  ANCSClientStateRequestedApp,
  ANCSClientStateAliveCheck,
  ANCSClientStateRetrying,
} ANCSClientState;

//! Notified, with no data, when the session ends or ANCS is found to be unusable.
PBL_WIRE_CHANNEL_DECLARE(ancs_disconnected_chan);

//! Starts a session on the connection of the phone: looks for the service, and subscribes to
//! it when the phone has it.
void ancs_create(uint16_t conn_handle);

//! Ends the session.
void ancs_destroy(void);

//! The services of the phone changed: looks for the service again.
void ancs_handle_services_changed(void);

typedef struct ble_addr ble_addr_t;

//! Get the identity address of the phone of the session.
//! @return True if there is a session and its peer address was copied to @p addr_out.
bool ancs_get_peer_addr(ble_addr_t *addr_out);

//! Whether the ANCS session is on the connection to the given peer.
bool ancs_is_connected_to_peer(const ble_addr_t *addr);

//! Performs an action on a notification, an enum pbl_bt_ancs_action. Any task.
void ancs_perform_action(uint32_t notification_uid, uint8_t action_id);
