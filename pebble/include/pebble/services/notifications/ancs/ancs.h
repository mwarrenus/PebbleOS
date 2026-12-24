/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#if __has_include(<nimble/ble.h>)
#include <nimble/ble.h>
#else
// Host unit tests build without NimBLE; layout matches ble_addr_t.
#ifndef PBL_BLE_ADDR_T_DEFINED
#define PBL_BLE_ADDR_T_DEFINED
typedef struct {
  uint8_t type;
  uint8_t val[6];
} ble_addr_t;
#endif
#endif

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

//! Ends the ANCS session if it belongs to @p conn_handle, and fails over to another connected
//! gateway if one is available.
void ancs_destroy_conn(uint16_t conn_handle);

//! The services of the phone changed: looks for the service again.
void ancs_handle_services_changed(void);

//! The services of @p conn_handle changed: rediscovers or probes ANCS on that connection.
void ancs_handle_services_changed_for(uint16_t conn_handle);

//! Get the identity address of the phone of the session.
//! @return True if there is a session and its peer address was copied to @p addr_out.
bool ancs_get_peer_addr(ble_addr_t *addr_out);

//! Whether the ANCS session is on the connection to the given peer.
bool ancs_is_connected_to_peer(const ble_addr_t *addr);

//! Performs an action on a notification, an enum pbl_bt_ancs_action. Any task.
void ancs_perform_action(uint32_t notification_uid, uint8_t action_id);
