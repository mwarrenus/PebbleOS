/* SPDX-FileCopyrightText: 2026 Core Devices LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <pbl/analytics/analytics.h>
#include <pbl/bluetooth/bond.h>
#include <pbl/bluetooth/clients/gap.h>
#include <pbl/bluetooth/gap.h>
#include <pbl/bluetooth/max_phones.h>
#include <pbl/kernel/mutex.h>
#include <pbl/kernel/work.h>
#include <pbl/logging/logging.h>
#include <pbl/util/size.h>

#include <host/ble_gap.h>
#include <host/ble_hs.h>
#include <pebble/services/bluetooth/advertising.h>
#include <pebble/services/bluetooth/bonding.h>
#include <pebble/services/bluetooth/gateway.h>
#include <pebble/services/bluetooth/link.h>
#include <syscfg/syscfg.h>

PBL_LOG_MODULE_DECLARE(service_bluetooth, CONFIG_SERVICE_BLUETOOTH_LOG_LEVEL);

struct link_conn {
  uint16_t conn_handle;
  bool is_gateway;
  ble_addr_t identity;
  char name[PBL_BT_DEVICE_NAME_BUFFER_SIZE];
};

static PBL_MUTEX_DEFINE(s_lock);
static struct ble_gap_event_listener s_listener;
static struct link_conn s_conns[MYNEWT_VAL(BLE_MAX_CONNECTIONS)];
static uint8_t s_num_connections;

/* s_lock must be held. */
static struct link_conn *prv_find_conn(uint16_t conn_handle) {
  if (conn_handle == BLE_HS_CONN_HANDLE_NONE) {
    return nullptr;
  }
  for (uint8_t i = 0U; i < s_num_connections; i++) {
    if (s_conns[i].conn_handle == conn_handle) {
      return &s_conns[i];
    }
  }
  return nullptr;
}

PBL_WIRE_CHANNEL_DEFINE(bt_connection_chan);
PBL_WIRE_CHANNEL_DEFINE(bt_peer_name_chan);

static void prv_notify_connection(bool connected) {
  pbl_wire_publish(&bt_connection_chan, (void *)(uintptr_t)connected);
}

static void prv_stop_interval_timers(void) {
  PBL_ANALYTICS_TIMER_STOP(ble_conn_itvl_min_time_ms);
  PBL_ANALYTICS_TIMER_STOP(ble_conn_itvl_mid_time_ms);
  PBL_ANALYTICS_TIMER_STOP(ble_conn_itvl_other_time_ms);
  PBL_ANALYTICS_TIMER_STOP(ble_conn_slave_lat0_time_ms);
}

/* How long the link spends at the intervals of the fast and of the slow response times. */
static void prv_start_interval_timers(const struct ble_gap_conn_desc *desc) {
  prv_stop_interval_timers();

  if (desc->conn_itvl == BLE_GAP_CONN_ITVL_MS(CONFIG_BT_RESPONSE_TIME_MIN_INTERVAL_MS)) {
    PBL_ANALYTICS_TIMER_START(ble_conn_itvl_min_time_ms);
  } else if (desc->conn_itvl >= BLE_GAP_CONN_ITVL_MS(CONFIG_BT_RESPONSE_TIME_MAX_INTERVAL_MIN_MS) &&
             desc->conn_itvl <= BLE_GAP_CONN_ITVL_MS(CONFIG_BT_RESPONSE_TIME_MAX_INTERVAL_MAX_MS)) {
    PBL_ANALYTICS_TIMER_START(ble_conn_itvl_mid_time_ms);
  } else {
    PBL_ANALYTICS_TIMER_START(ble_conn_itvl_other_time_ms);
  }

  /* The intervals do not tell a link that never got its latency: several times the duty. */
  if (desc->conn_latency == 0) {
    PBL_ANALYTICS_TIMER_START(ble_conn_slave_lat0_time_ms);
  }
}

static void prv_count_disconnect(uint8_t reason) {
  switch (reason) {
    case BLE_ERR_CONN_SPVN_TMO:
      PBL_ANALYTICS_ADD(ble_disconnect_conn_spvn_tmo_count, 1);
      break;
    case BLE_ERR_REM_USER_CONN_TERM:
      PBL_ANALYTICS_ADD(ble_disconnect_rem_user_term_count, 1);
      break;
    case BLE_ERR_CONN_TERM_LOCAL:
      PBL_ANALYTICS_ADD(ble_disconnect_conn_term_local_count, 1);
      break;
    case BLE_ERR_LMP_LL_RSP_TMO:
      PBL_ANALYTICS_ADD(ble_disconnect_lmp_ll_rsp_tmo_count, 1);
      break;
    case BLE_ERR_CONN_ESTABLISHMENT:
      PBL_ANALYTICS_ADD(ble_disconnect_conn_establishment_count, 1);
      break;
    default:
      PBL_ANALYTICS_ADD(ble_disconnect_other_count, 1);
      break;
  }
}

static bool prv_is_bonded(const struct ble_gap_conn_desc *desc) {
  return pbl_bt_bond_get(&desc->peer_id_addr, nullptr) == 0;
}

/* s_lock must be held. */
static void prv_update_gateway(struct link_conn *conn) {
  struct ble_gap_conn_desc desc;

  if (conn == nullptr || conn->is_gateway || ble_gap_conn_find(conn->conn_handle, &desc) != 0 ||
      !desc.sec_state.encrypted || !prv_is_bonded(&desc)) {
    return;
  }

  conn->is_gateway = true;
  conn->identity = desc.peer_id_addr;
  bt_gateway_connected(conn->conn_handle);
}

static void prv_handle_connect(const struct ble_gap_event *event) {
  struct ble_gap_conn_desc desc;
  bool first_conn;

  if (event->connect.status != 0 || ble_gap_conn_find(event->connect.conn_handle, &desc) != 0) {
    return;
  }

  PBL_LOG_INFO("Connected: handle %u, interval %u, latency %u, timeout %u", desc.conn_handle,
               desc.conn_itvl, desc.conn_latency, desc.supervision_timeout);

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  first_conn = (s_num_connections == 0U);
  struct link_conn *conn = prv_find_conn(desc.conn_handle);
  if (conn == nullptr && s_num_connections < PBL_ARRAY_SIZE(s_conns)) {
    conn = &s_conns[s_num_connections++];
  }
  if (conn != nullptr) {
    *conn = (struct link_conn){
      .conn_handle = desc.conn_handle,
      .is_gateway = false,
      .identity = desc.peer_id_addr,
    };
  }
  pbl_mutex_unlock(&s_lock);

  if (first_conn) {
    prv_start_interval_timers(&desc);
  }
  prv_notify_connection(true);
}

static void prv_handle_disconnect(const struct ble_gap_event *event) {
  /* What is left of the host's reason is HCI's. */
  const uint8_t reason = (uint8_t)event->disconnect.reason;
  const uint16_t conn_handle = event->disconnect.conn.conn_handle;
  bool was_gateway = false;
  bool any_left = false;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  bool known = false;
  for (uint8_t i = 0U; i < s_num_connections; i++) {
    if (s_conns[i].conn_handle == conn_handle) {
      was_gateway = s_conns[i].is_gateway;
      // Preserve order of remaining connections so primary stays slot 0 when possible.
      for (uint8_t j = i; j + 1U < s_num_connections; j++) {
        s_conns[j] = s_conns[j + 1U];
      }
      s_num_connections--;
      known = true;
      break;
    }
  }
  any_left = (s_num_connections > 0U);
  pbl_mutex_unlock(&s_lock);

  if (!known) {
    return;
  }

  PBL_LOG_INFO("Disconnected: handle %u, reason 0x%02x", conn_handle, reason);

  if (!any_left) {
    prv_stop_interval_timers();
  }
  prv_count_disconnect(reason);
  prv_notify_connection(any_left);
  if (was_gateway) {
    if (any_left) {
      bt_gateway_disconnected_conn(conn_handle);
    } else {
      bt_gateway_disconnected();
    }
  }
}

static void prv_handle_enc_change(const struct ble_gap_event *event) {
  if (event->enc_change.status != 0) {
    PBL_LOG_ERR("Encryption failed (0x%04x)", (uint16_t)event->enc_change.status);
    return;
  }

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  prv_update_gateway(prv_find_conn(event->enc_change.conn_handle));
  pbl_mutex_unlock(&s_lock);
}

static void prv_handle_conn_update(const struct ble_gap_event *event) {
  struct ble_gap_conn_desc desc;

  if (event->conn_update.status != 0) {
    PBL_LOG_ERR("Connection parameters update failed (0x%04x)",
                (uint16_t)event->conn_update.status);
    return;
  }

  if (ble_gap_conn_find(event->conn_update.conn_handle, &desc) != 0) {
    return;
  }

  PBL_LOG_INFO("Connection parameters: interval %u, latency %u, timeout %u", desc.conn_itvl,
               desc.conn_latency, desc.supervision_timeout);
  prv_start_interval_timers(&desc);
  PBL_ANALYTICS_ADD(ble_conn_param_update_count, 1);
}

static int prv_gap_event(struct ble_gap_event *event, void *arg) {
  switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
      prv_handle_connect(event);
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      prv_handle_disconnect(event);
      break;
    case BLE_GAP_EVENT_ENC_CHANGE:
      prv_handle_enc_change(event);
      break;
    case BLE_GAP_EVENT_CONN_UPDATE:
      prv_handle_conn_update(event);
      break;
    default:
      break;
  }

  return 0;
}

void bt_link_init(void) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_num_connections = 0U;
  memset(s_conns, 0, sizeof(s_conns));
  pbl_mutex_unlock(&s_lock);

  /* Listeners outlive the stack: a second registration is refused. */
  (void)ble_gap_event_listener_register(&s_listener, prv_gap_event, nullptr);
}

void bt_link_deinit(void) {
  uint16_t conn_handles[MYNEWT_VAL(BLE_MAX_CONNECTIONS)];
  uint8_t num_connections;
  bool had_gateway = false;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  num_connections = s_num_connections;
  for (uint8_t i = 0U; i < num_connections; i++) {
    conn_handles[i] = s_conns[i].conn_handle;
    had_gateway = had_gateway || s_conns[i].is_gateway;
  }
  s_num_connections = 0U;
  pbl_mutex_unlock(&s_lock);

  /* The disconnection may not be reported once the stack stops. */
  prv_notify_connection(false);
  if (had_gateway) {
    bt_gateway_disconnected();
  }

  for (uint8_t i = 0U; i < num_connections; i++) {
    (void)ble_gap_terminate(conn_handles[i], BLE_ERR_REM_USER_CONN_TERM);
  }
}

uint16_t bt_link_get_conn_handle(void) {
  uint16_t conn_handle;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  conn_handle = (s_num_connections > 0U) ? s_conns[0].conn_handle : BLE_HS_CONN_HANDLE_NONE;
  pbl_mutex_unlock(&s_lock);

  return conn_handle;
}

bool bt_link_is_connected(void) {
  return bt_link_get_conn_handle() != BLE_HS_CONN_HANDLE_NONE;
}

uint8_t bt_link_num_connections(void) {
  uint8_t count;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  count = s_num_connections;
  pbl_mutex_unlock(&s_lock);

  return count;
}

bool bt_link_is_max_connections_reached(void) {
  return bt_link_num_connections() >= pbl_bt_get_max_phones();
}

void bt_link_enforce_max_connections(void) {
  uint16_t excess[MYNEWT_VAL(BLE_MAX_CONNECTIONS)];
  uint8_t num_excess = 0U;
  const uint8_t max_phones = pbl_bt_get_max_phones();

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  for (uint8_t i = max_phones; i < s_num_connections; i++) {
    excess[num_excess++] = s_conns[i].conn_handle;
  }
  pbl_mutex_unlock(&s_lock);

  for (uint8_t i = 0U; i < num_excess; i++) {
    PBL_LOG_INFO("Enforcing max_phones (%u): disconnecting secondary connection %u", max_phones,
                 excess[i]);
    (void)ble_gap_terminate(excess[i], BLE_ERR_REM_USER_CONN_TERM);
  }
}

bool bt_link_is_connected_to(const ble_addr_t *identity) {
  uint16_t conn_handles[MYNEWT_VAL(BLE_MAX_CONNECTIONS)];
  uint8_t num_connections;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  num_connections = s_num_connections;
  for (uint8_t i = 0U; i < num_connections; i++) {
    conn_handles[i] = s_conns[i].conn_handle;
  }
  pbl_mutex_unlock(&s_lock);

  for (uint8_t i = 0U; i < num_connections; i++) {
    struct ble_gap_conn_desc desc;

    if (ble_gap_conn_find(conn_handles[i], &desc) == 0 &&
        ble_addr_cmp(&desc.peer_id_addr, identity) == 0) {
      return true;
    }
  }
  return false;
}

static void prv_peer_name_changed_cb(void *data) {
  const uint16_t conn_handle = (uint16_t)(uintptr_t)data;
  ble_addr_t identity;
  char name[PBL_BT_DEVICE_NAME_BUFFER_SIZE];

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  const struct link_conn *conn = prv_find_conn(conn_handle);
  if (conn == nullptr) {
    pbl_mutex_unlock(&s_lock);
    return;
  }
  identity = conn->identity;
  strncpy(name, conn->name, sizeof(name) - 1);
  name[sizeof(name) - 1] = '\0';
  pbl_mutex_unlock(&s_lock);

  if (pbl_bt_bond_get(&identity, nullptr) != 0) {
    return;
  }

  bt_bonding_set_peer_name(&identity, name);
  pbl_wire_publish(&bt_peer_name_chan, nullptr);
}

static void prv_peer_name_cb(uint16_t conn_handle, const char *name) {
  struct ble_gap_conn_desc desc;
  bool known = false;

  if (ble_gap_conn_find(conn_handle, &desc) != 0) {
    return;
  }

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  struct link_conn *conn = prv_find_conn(conn_handle);
  if (conn != nullptr) {
    conn->identity = desc.peer_id_addr;
    strncpy(conn->name, name, sizeof(conn->name) - 1);
    conn->name[sizeof(conn->name) - 1] = '\0';
    known = true;
  }
  pbl_mutex_unlock(&s_lock);

  /* Always schedule storage so flash is updated and name-change subscribers are notified. */
  if (known) {
    (void)pbl_sys_work_call(prv_peer_name_changed_cb, (void *)(uintptr_t)conn_handle);
  }
}

void bt_link_read_peer_name(void) {
  uint16_t conn_handles[MYNEWT_VAL(BLE_MAX_CONNECTIONS)];
  uint8_t num_connections;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  num_connections = s_num_connections;
  for (uint8_t i = 0U; i < num_connections; i++) {
    conn_handles[i] = s_conns[i].conn_handle;
  }
  pbl_mutex_unlock(&s_lock);

  for (uint8_t i = 0U; i < num_connections; i++) {
    pbl_bt_gapc_read_name(conn_handles[i], prv_peer_name_cb);
  }
}

static void prv_copy_name(const char *src, char *dst, size_t size) {
  if (size == 0U) {
    return;
  }
  strncpy(dst, src ? src : "", size);
  dst[size - 1] = '\0';
}

void bt_link_copy_peer_name(char *name, size_t size) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  prv_copy_name((s_num_connections > 0U) ? s_conns[0].name : nullptr, name, size);
  pbl_mutex_unlock(&s_lock);
}

void bt_link_copy_peer_name_for(const ble_addr_t *identity, char *name, size_t size) {
  const char *found = nullptr;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  for (uint8_t i = 0U; i < s_num_connections; i++) {
    if (ble_addr_cmp(&s_conns[i].identity, identity) == 0) {
      found = s_conns[i].name;
      break;
    }
  }
  prv_copy_name(found, name, size);
  pbl_mutex_unlock(&s_lock);
}

void bt_link_handle_bond_added(void) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  for (uint8_t i = 0U; i < s_num_connections; i++) {
    prv_update_gateway(&s_conns[i]);
  }
  pbl_mutex_unlock(&s_lock);

  bt_link_read_peer_name();
}

void bt_link_handle_bond_deleted(void) {
  uint16_t to_terminate[MYNEWT_VAL(BLE_MAX_CONNECTIONS)];
  uint8_t num_terminate = 0U;
  struct ble_gap_conn_desc desc;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  uint8_t remaining_gateways = 0U;
  for (uint8_t i = 0U; i < s_num_connections; i++) {
    if (s_conns[i].is_gateway) {
      remaining_gateways++;
    }
  }
  for (uint8_t i = 0U; i < s_num_connections; i++) {
    if (s_conns[i].is_gateway && ble_gap_conn_find(s_conns[i].conn_handle, &desc) == 0 &&
        !prv_is_bonded(&desc)) {
      /* The disconnection that follows is no longer the gateway's. */
      const uint16_t handle = s_conns[i].conn_handle;
      to_terminate[num_terminate++] = handle;
      s_conns[i].is_gateway = false;
      remaining_gateways--;
      if (remaining_gateways == 0U) {
        bt_gateway_disconnected();
      } else {
        bt_gateway_disconnected_conn(handle);
      }
    }
  }
  pbl_mutex_unlock(&s_lock);

  for (uint8_t i = 0U; i < num_terminate; i++) {
    (void)ble_gap_terminate(to_terminate[i], BLE_ERR_REM_USER_CONN_TERM);
  }
}
