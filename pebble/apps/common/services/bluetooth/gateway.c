/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <pbl/bluetooth/bond.h>
#include <pbl/bluetooth/clients/service_changed.h>
#include <pbl/bluetooth/responsiveness.h>
#include <pbl/logging/logging.h>
#include <pbl/pp/transports/gatt.h>
#include <pbl/util/size.h>

#include <pebble/services/bluetooth/advertising.h>
#include <pebble/services/bluetooth/gateway.h>
#if defined(CONFIG_BT_AMS_CLIENT)
#include <pebble/services/music_ams.h>
#endif
#if defined(CONFIG_BT_ANCS_CLIENT)
#include <pebble/services/notifications/ancs/ancs.h>
#endif

#include <pebble/core/event_loop.h>
#include <pebble/services/mfg_serials.h>
#include <syscfg/syscfg.h>

PBL_LOG_MODULE_DECLARE(service_bluetooth, CONFIG_SERVICE_BLUETOOTH_LOG_LEVEL);

//! How long the connection is kept fast for the clients to find their services.
#define DISCOVERY_RESPONSE_TIME_SECS 30
#define GATEWAY_MAX                  MYNEWT_VAL(BLE_MAX_CONNECTIONS)

#if defined(CONFIG_PP_TRANSPORT_GATT)
_Static_assert(PBL_PP_GATT_SERIAL_NUMBER_SIZE == MFG_SERIAL_NUMBER_SIZE);
#endif

struct gateway_slot {
  bool active;
  uint16_t conn_handle;
  //! Tells indications of a gateway that is gone from those of the current one in this slot.
  uint32_t generation;
  struct pbl_bt_responsiveness_req response_time_req;
  struct pbl_bt_service_changed_client service_changed;
};

static struct gateway_slot s_gateways[GATEWAY_MAX];

static bool prv_service_changed_notify_rx(uint16_t conn_handle, uint16_t attr_handle,
                                          struct os_mbuf *om) {
  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_gateways); i++) {
    if (pbl_bt_service_changed_client_notify_rx(&s_gateways[i].service_changed, conn_handle,
                                                attr_handle, om)) {
      return true;
    }
  }
  return false;
}

PBL_BT_GATTC_NOTIFY_LISTENER_DEFINE(s_service_changed, prv_service_changed_notify_rx);

static struct gateway_slot *prv_find_slot(uint16_t conn_handle) {
  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_gateways); i++) {
    if (s_gateways[i].active && s_gateways[i].conn_handle == conn_handle) {
      return &s_gateways[i];
    }
  }
  return nullptr;
}

static size_t prv_active_count(void) {
  size_t count = 0U;
  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_gateways); i++) {
    if (s_gateways[i].active) {
      count++;
    }
  }
  return count;
}

static void prv_rediscover_all_main_cb(void *data) {
  const uint32_t expected_gen = (uint32_t)(uintptr_t)data;
  bool any_active = false;
  uint32_t total_gen = 0U;

  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_gateways); i++) {
    if (s_gateways[i].active) {
      any_active = true;
    }
    total_gen += s_gateways[i].generation;
  }

  if (!any_active || expected_gen != total_gen) {
    return;
  }

  PBL_LOG_INFO("Service Changed: looking for the services again");

#if defined(CONFIG_PP_TRANSPORT_GATT)
  pbl_pp_gatt_handle_services_changed();
#endif
#if defined(CONFIG_BT_ANCS_CLIENT)
  ancs_handle_services_changed();
#endif
#if defined(CONFIG_BT_AMS_CLIENT)
  ams_handle_services_changed();
#endif
}

static void prv_slot_services_changed_main_cb(void *data) {
  const uintptr_t packed = (uintptr_t)data;
  const size_t slot_idx = packed & 0xffU;
  const uint32_t gen = (uint32_t)(packed >> 8);

  if (slot_idx >= PBL_ARRAY_SIZE(s_gateways)) {
    return;
  }
  struct gateway_slot *slot = &s_gateways[slot_idx];
  if (!slot->active || slot->generation != gen) {
    return;
  }

  PBL_LOG_INFO("Service Changed (handle %u): looking for the services again", slot->conn_handle);

  if (prv_active_count() <= 1U) {
#if defined(CONFIG_PP_TRANSPORT_GATT)
    pbl_pp_gatt_handle_services_changed();
#endif
#if defined(CONFIG_BT_ANCS_CLIENT)
    ancs_handle_services_changed();
#endif
#if defined(CONFIG_BT_AMS_CLIENT)
    ams_handle_services_changed();
#endif
    return;
  }

#if defined(CONFIG_PP_TRANSPORT_GATT)
  pbl_pp_gatt_handle_services_changed_for(slot->conn_handle);
#endif
#if defined(CONFIG_BT_ANCS_CLIENT)
  ancs_handle_services_changed_for(slot->conn_handle);
#endif
#if defined(CONFIG_BT_AMS_CLIENT)
  ams_handle_services_changed_for(slot->conn_handle);
#endif
}

void bt_gateway_rediscover(void) {
  uint32_t total_gen = 0U;
  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_gateways); i++) {
    total_gen += s_gateways[i].generation;
  }
  main_work_call(prv_rediscover_all_main_cb, (void *)(uintptr_t)total_gen);
}

// On the host task. Whatever the handles affected, each client looks for its service again.
static void prv_services_changed(struct pbl_bt_service_changed_client *client,
                                 uint16_t start_handle, uint16_t end_handle) {
  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_gateways); i++) {
    if (&s_gateways[i].service_changed == client) {
      const uintptr_t packed = ((uintptr_t)s_gateways[i].generation << 8) | (i & 0xffU);
      main_work_call(prv_slot_services_changed_main_cb, (void *)packed);
      return;
    }
  }
}

// -------------------------------------------------------------------------------------------------

static void prv_connected_main_cb(void *data) {
  const uint16_t conn_handle = (uint16_t)(uintptr_t)data;
  struct gateway_slot *slot = prv_find_slot(conn_handle);

  if (slot == nullptr) {
    for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_gateways); i++) {
      if (!s_gateways[i].active) {
        slot = &s_gateways[i];
        break;
      }
    }
  }
  if (slot == nullptr) {
    PBL_LOG_ERR("No free gateway slot for handle %u", conn_handle);
    return;
  }

  PBL_LOG_DBG("Connected to Gateway (handle %u)!", conn_handle);

  pbl_bt_responsiveness_request(conn_handle, &slot->response_time_req, PBL_BT_RESPONSE_TIME_MIN,
                                DISCOVERY_RESPONSE_TIME_SECS);

  ++slot->generation;
  slot->conn_handle = conn_handle;
  slot->active = true;

  // Each looks for its service, in this order: the session with the phone app comes first.
#if defined(CONFIG_PP_TRANSPORT_GATT)
  pbl_pp_gatt_create();
  pbl_pp_gatt_discover(conn_handle);
#endif
  const int rc = pbl_bt_service_changed_client_start(&slot->service_changed, conn_handle,
                                                     prv_services_changed);
  if (rc != 0) {
    PBL_LOG_ERR("Could not look for Service Changed (%d)", rc);
  }
#if defined(CONFIG_BT_ANCS_CLIENT)
  ancs_create(conn_handle);
#endif
#if defined(CONFIG_BT_AMS_CLIENT)
  ams_create(conn_handle);
#endif
}

static void prv_disconnected_all_main_cb(void *data) {
  PBL_LOG_DBG("Disconnected from Gateway!");

  for (size_t i = 0U; i < PBL_ARRAY_SIZE(s_gateways); i++) {
    if (s_gateways[i].active) {
      s_gateways[i].active = false;
      pbl_bt_service_changed_client_stop(&s_gateways[i].service_changed);
    }
  }
#if defined(CONFIG_PP_TRANSPORT_GATT)
  pbl_pp_gatt_destroy();
#endif
#if defined(CONFIG_BT_AMS_CLIENT)
  ams_destroy();
#endif
#if defined(CONFIG_BT_ANCS_CLIENT)
  ancs_destroy();
#endif
}

static void prv_disconnected_conn_main_cb(void *data) {
  const uint16_t conn_handle = (uint16_t)(uintptr_t)data;
  struct gateway_slot *slot = prv_find_slot(conn_handle);

  if (slot == nullptr) {
    return;
  }

  PBL_LOG_DBG("Disconnected from Gateway (handle %u)!", conn_handle);
  slot->active = false;
  pbl_bt_service_changed_client_stop(&slot->service_changed);

  if (prv_active_count() == 0U) {
#if defined(CONFIG_PP_TRANSPORT_GATT)
    pbl_pp_gatt_destroy();
#endif
#if defined(CONFIG_BT_AMS_CLIENT)
    ams_destroy();
#endif
#if defined(CONFIG_BT_ANCS_CLIENT)
    ancs_destroy();
#endif
    return;
  }

#if defined(CONFIG_PP_TRANSPORT_GATT)
  pbl_pp_gatt_disconnect(conn_handle);
#endif
#if defined(CONFIG_BT_AMS_CLIENT)
  ams_destroy_conn(conn_handle);
#endif
#if defined(CONFIG_BT_ANCS_CLIENT)
  ancs_destroy_conn(conn_handle);
#endif
}

void bt_gateway_connected(uint16_t conn_handle) {
  main_work_call(prv_connected_main_cb, (void *)(uintptr_t)conn_handle);
}

void bt_gateway_disconnected(void) {
  main_work_call(prv_disconnected_all_main_cb, nullptr);
}

void bt_gateway_disconnected_conn(uint16_t conn_handle) {
  main_work_call(prv_disconnected_conn_main_cb, (void *)(uintptr_t)conn_handle);
}

// -------------------------------------------------------------------------------------------------
void bt_gateway_init(void) {
#if defined(CONFIG_PP_TRANSPORT_GATT)
  const struct pbl_pp_gatt_config config = {
    .serial_number = mfg_get_serial_number(),
    .set_responsiveness = pbl_bt_responsiveness_request,
  };

  pbl_pp_gatt_configure(&config);
  pbl_pp_gatt_reset_disconnect_counter();
#endif

  bt_advertising_set_reconnectable(pbl_bt_bond_count() > 0);
}

#ifdef CONFIG_SHELL
#include <pbl/shell/shell.h>

static int prv_cmd_rediscover(const struct pbl_shell *sh, size_t argc, char **argv) {
  bt_gateway_rediscover();
  return 0;
}

PBL_SHELL_SUBCMD_ADD(sub_pebble_bt, rediscover, nullptr, "Look for the services of the phone again",
                     prv_cmd_rediscover, 0, 0);
#endif
