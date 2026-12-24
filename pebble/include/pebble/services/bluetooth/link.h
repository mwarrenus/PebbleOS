/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stddef.h>
#include <stdint.h>

#include <pbl/bluetooth/responsiveness.h>
#include <pbl/wire/wire.h>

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
#include <pebble/core/pebble_tasks.h>

/**
 * @defgroup services_bluetooth_link Link
 * @ingroup services_bluetooth
 * @brief The connections of the watch: up to max_phones centrals, each becoming a gateway once
 * encrypted and bonded.
 *
 * A link becomes a gateway once it is encrypted and its peer is bonded: only then are the
 * services of that phone used. That, and the loss of it, is told to the gateway service; any
 * connection and disconnection publishes on @ref bt_connection_chan.
 * @{
 */

/**
 * @brief Published when a central connects or disconnects, with whether it is connected as data.
 *
 * The data is a @c bool cast to a pointer: `(bool)(uintptr_t)data`.
 */
PBL_WIRE_CHANNEL_DECLARE(bt_connection_chan);

/** @brief Published, with no data, when the kept device name of a bonded peer changes. */
PBL_WIRE_CHANNEL_DECLARE(bt_peer_name_chan);

/** @brief Start following the link. Call once the stack runs. */
void bt_link_init(void);

/** @brief Drop the link, reporting its gateway as lost. Call before the stack stops. */
void bt_link_deinit(void);

/**
 * @brief Get the connection handle of the link.
 *
 * @return The handle, @c BLE_HS_CONN_HANDLE_NONE if not connected.
 */
uint16_t bt_link_get_conn_handle(void);

/** @brief Tell whether a central is connected. */
bool bt_link_is_connected(void);

/** @brief How many centrals are connected. */
uint8_t bt_link_num_connections(void);

/** @brief Tell whether the max_phones connection limit is reached. */
bool bt_link_is_max_connections_reached(void);

/** @brief Disconnect secondary connections beyond the max_phones limit. */
void bt_link_enforce_max_connections(void);

/**
 * @brief Tell whether a bonded peer is currently connected.
 *
 * @param identity Identity address of the peer.
 */
bool bt_link_is_connected_to(const ble_addr_t *identity);

/**
 * @brief Read the device name of each connected peer.
 *
 * The name of a bonded peer is kept with its bond, and @ref bt_peer_name_chan is
 * published on when it changes.
 */
void bt_link_read_peer_name(void);

/**
 * @brief Copy the device name of the primary peer, empty until it has been read.
 *
 * @param[out] name The name.
 * @param size Size of @p name.
 */
void bt_link_copy_peer_name(char *name, size_t size);

/**
 * @brief Copy the device name of a connected peer, empty until it has been read.
 *
 * @param identity Identity address of the peer.
 * @param[out] name The name.
 * @param size Size of @p name.
 */
void bt_link_copy_peer_name_for(const ble_addr_t *identity, char *name, size_t size);

/** @brief Tell that a bond was added: the link may be the gateway's now. */
void bt_link_handle_bond_added(void);

/** @brief Tell that a bond was deleted: if it was the gateway's, the link is dropped. */
void bt_link_handle_bond_deleted(void);

/** @} */
