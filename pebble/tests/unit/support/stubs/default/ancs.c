/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <pbl/kernel/compiler.h>

#include <pebble/services/notifications/ancs/ancs.h>

PBL_WEAK void ancs_perform_action(uint32_t notification_uid, uint8_t action_id) {
}

PBL_WEAK struct pbl_wire_channel ancs_disconnected_chan;

PBL_WEAK bool ancs_get_peer_addr(ble_addr_t *addr_out) {
  (void)addr_out;
  return false;
}

PBL_WEAK bool ancs_is_connected_to_peer(const ble_addr_t *addr) {
  (void)addr;
  return false;
}
