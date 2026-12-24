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

//! @file
//! The session with the Apple Media Service of the phone: it registers for the
//! player, the queue and the track with the AMS client, and is the music server the music
//! service controls the phone through. Main only.

//! Starts a session on the connection of the phone: looks for the service, and subscribes to
//! it when the phone has it.
void ams_create(uint16_t conn_handle);

//! Ends the session.
void ams_destroy(void);

//! Ends the AMS session if it belongs to @p conn_handle, and fails over to another connected
//! gateway if one is available.
void ams_destroy_conn(uint16_t conn_handle);

//! The services of the phone changed: looks for the service again.
void ams_handle_services_changed(void);

//! The services of @p conn_handle changed: rediscovers or probes AMS on that connection.
void ams_handle_services_changed_for(uint16_t conn_handle);

//! Get the identity address of the phone of the session.
//! @return True if there is a session and its peer address was copied to @p addr_out.
bool ams_get_peer_addr(ble_addr_t *addr_out);

//! Whether the AMS session is on the connection to the given peer.
bool ams_is_connected_to_peer(const ble_addr_t *addr);

//! Disconnect AMS from the music service if currently registered. No-op otherwise.
//! Some Android phones expose something that looks like an AMS GATT service,
//! letting AMS grab the music slot before we learn the remote is Android. The PP
//! music endpoint calls this on Android-detect so it can take over the slot.
void ams_music_disconnect(void);

//! For testing purposes.
//! @return The debug name with which AMS registers itself with the music.c service.
const char *ams_music_server_debug_name(void);

//! For testing purposes.
//! @return Whether AMS has registered itself for updates of all entities (Player, Queue and Track).
bool ams_is_registered_for_all_entity_updates(void);
