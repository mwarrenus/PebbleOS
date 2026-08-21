/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdint.h>

/**
 * @defgroup bluetooth_max_phones Maximum phone connections
 * @ingroup bluetooth
 * @brief How many phones may be bonded and connected at once.
 * @{
 */

/**
 * @brief Get the maximum number of phone connections allowed (1 or 2).
 *
 * @return The stored setting; 1 by default.
 */
uint8_t pbl_bt_get_max_phones(void);

/**
 * @brief Store the maximum number of phone connections allowed (1 or 2).
 *
 * @param max_phones The new setting; values other than 1 or 2 are ignored.
 */
void pbl_bt_set_max_phones(uint8_t max_phones);

/** @} */
