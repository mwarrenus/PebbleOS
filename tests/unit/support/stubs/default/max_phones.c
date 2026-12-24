/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <stdint.h>

#include <pbl/bluetooth/max_phones.h>
#include <pbl/kernel/compiler.h>

uint8_t PBL_WEAK pbl_bt_get_max_phones(void) {
  return 1;
}

void PBL_WEAK pbl_bt_set_max_phones(uint8_t max_phones) {
  (void)max_phones;
}
