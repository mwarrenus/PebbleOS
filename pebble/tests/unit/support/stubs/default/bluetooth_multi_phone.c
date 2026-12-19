/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <stdint.h>

#include <pbl/bluetooth/max_phones.h>
#include <pbl/kernel/compiler.h>

#include <pebble/services/bluetooth/bonding.h>
#include <pebble/services/bluetooth/link.h>

uint8_t PBL_WEAK pbl_bt_get_max_phones(void) {
  return 1;
}

void PBL_WEAK pbl_bt_set_max_phones(uint8_t max_phones) {
  (void)max_phones;
}

int PBL_WEAK bt_bonding_get_pairing_index(const ble_addr_t *addr) {
  (void)addr;
  return 0;
}

const char *PBL_WEAK bt_bonding_get_connection_marker_prefix(const ble_addr_t *addr) {
  (void)addr;
  return "";
}

uint8_t PBL_WEAK bt_link_num_connections(void) {
  return 0;
}
