/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <pbl/bluetooth/max_phones.h>
#include <pbl/logging/logging.h>
#include <pbl/settings/settings.h>
#include <pbl/util/units.h>

PBL_LOG_MODULE_DECLARE(bt, CONFIG_BT_LOG_LEVEL);

// The same file the firmware's Bluetooth settings live in (bt_settings.c).
#define FILE_NAME "/bt_settings"
#define FILE_SIZE PBL_KIB(1)

static const char s_key_max_phones[] = "max_phones";

uint8_t pbl_bt_get_max_phones(void) {
  struct pbl_settings_file file;
  uint8_t value = 1U;

  if (pbl_settings_open(&file, FILE_NAME, FILE_SIZE) == 0) {
    if (pbl_settings_get(&file, s_key_max_phones, strlen(s_key_max_phones), &value,
                         sizeof(value)) != 0 ||
        (value != 1U && value != 2U)) {
      value = 1U;
    }
    pbl_settings_close(&file);
  }

  return value;
}

void pbl_bt_set_max_phones(uint8_t max_phones) {
  struct pbl_settings_file file;
  int ret;

  if (max_phones != 1U && max_phones != 2U) {
    return;
  }

  ret = pbl_settings_open(&file, FILE_NAME, FILE_SIZE);
  if (ret == 0) {
    ret = pbl_settings_set(&file, s_key_max_phones, strlen(s_key_max_phones), &max_phones,
                           sizeof(max_phones));
    pbl_settings_close(&file);
  }

  if (ret != 0) {
    PBL_LOG_ERR("Could not store the max phones setting (%d)", ret);
  }
}
