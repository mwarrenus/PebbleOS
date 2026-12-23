/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>

#include <pbl/bluetooth/gap.h>
#include <pbl/bluetooth/prf_store.h>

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

/**
 * @defgroup services_bluetooth_bonding Bonding
 * @ingroup services_bluetooth
 * @brief What the firmware does with the bonds the Bluetooth stack keeps.
 *
 * At most max_phones bonds are kept (see pbl_bt_get_max_phones()): bonding with a new peer
 * deletes the excess. The stack's store shares one of them with the PRF store, which the
 * recovery firmware uses. The PRF store also has that phone's name and the root keys. The
 * name of each bonded peer is kept with its bond, so every phone has its name stored.
 * @{
 */

/**
 * @brief Prune the stack's bonds to max_phones before it starts, keeping the one the PRF
 * store has, if any.
 */
void bt_bonding_init(void);

/**
 * @brief Get the root keys, generating them the first time.
 *
 * @param[out] keys Array of @c PBL_BT_PRF_STORE_ROOT_KEY_NUM keys, indexed by key type.
 * @retval 0 on success.
 * @return A negative errno if the stored keys could not be read, or new ones generated.
 */
int bt_bonding_get_root_keys(uint8_t keys[][PBL_BT_PRF_STORE_KEY_SIZE]);

/**
 * @brief Get the name of a bonded peer.
 *
 * @param addr Identity address of the peer.
 * @param[out] name Buffer of @c PBL_BT_DEVICE_NAME_BUFFER_SIZE bytes.
 * @return True if a name is stored for the peer.
 */
bool bt_bonding_get_peer_name(const ble_addr_t *addr, char *name);

/**
 * @brief Store the name of a bonded peer.
 *
 * @param addr Identity address of the peer.
 * @param name The name.
 */
void bt_bonding_set_peer_name(const ble_addr_t *addr, const char *name);

/**
 * @brief Get the 0-based index of a bond in enumeration order.
 *
 * @param addr Identity address of the peer.
 * @return The index, or -1 if the peer is not bonded.
 */
int bt_bonding_get_pairing_index(const ble_addr_t *addr);

/**
 * @brief Get the marker prefix telling which phone something came from.
 *
 * @param addr Identity address of the peer.
 * @return "(1) ", "(2) ", or "" if the peer is not bonded or beyond the second.
 */
const char *bt_bonding_get_connection_marker_prefix(const ble_addr_t *addr);

/** @} */
