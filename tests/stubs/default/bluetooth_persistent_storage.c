/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <pbl/bluetooth/id.h>
#include <pbl/bluetooth/types.h>
#include <pbl/kernel/compiler.h>
#include <pbl/services/comm_session/session_remote_version.h>

void PBL_WEAK
bt_persistent_storage_get_cached_system_capabilities(PebbleProtocolCapabilities *capabilities_out) {
  if (capabilities_out) {
    capabilities_out->flags = 0;
  }
}

uint8_t PBL_WEAK bt_persistent_storage_get_max_phones(void) {
  return 1;
}

void PBL_WEAK bt_persistent_storage_set_max_phones(uint8_t max_phones) {
}

int PBL_WEAK bt_persistent_storage_get_ble_pairing_index_by_id(pbl_bt_bonding_id_t bonding_id) {
  return (bonding_id != PBL_BT_BONDING_ID_INVALID) ? 0 : -1;
}

const char *PBL_WEAK bt_persistent_storage_get_connection_marker_prefix(pbl_bt_bonding_id_t bonding_id) {
  return "";
}

pbl_bt_bonding_id_t PBL_WEAK bt_persistent_storage_get_ble_ancs_bonding(void) {
  return 1;
}

