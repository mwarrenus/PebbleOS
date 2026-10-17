/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <pbl/kernel/compiler.h>

#include <comm/ble/kernel_le_client/ancs/ancs.h>

PBL_WEAK void ancs_perform_action(uint32_t notification_uid, uint8_t action_id) {
}

pbl_bt_bonding_id_t PBL_WEAK ancs_get_bonding_id(void) {
  return PBL_BT_BONDING_ID_INVALID;
}

bool PBL_WEAK ancs_is_connected_to_device(const struct pbl_bt_device_internal *device) {
  return false;
}

