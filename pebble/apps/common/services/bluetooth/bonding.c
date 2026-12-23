/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <string.h>

#include <pbl/bluetooth/bond.h>
#include <pbl/bluetooth/gap.h>
#include <pbl/bluetooth/max_phones.h>
#include <pbl/bluetooth/prf_store.h>
#include <pbl/drivers/rng.h>
#include <pbl/kernel/mutex.h>
#include <pbl/logging/logging.h>
#include <pbl/settings/settings.h>
#include <pbl/util/size.h>
#include <pbl/util/units.h>

#include <pebble/services/bluetooth/advertising.h>
#include <pebble/services/bluetooth/bluetooth_ctl.h>
#include <pebble/services/bluetooth/bonding.h>
#include <pebble/services/bluetooth/handsfree.h>
#include <pebble/services/bluetooth/link.h>
#include <pebble/services/bluetooth/pairability.h>
#include <syscfg/syscfg.h>

PBL_LOG_MODULE_DECLARE(service_bluetooth, CONFIG_SERVICE_BLUETOOTH_LOG_LEVEL);

static int prv_get_prf_pairing(struct pbl_bt_bond_keys *keys, char *name) {
  memset(keys, 0, sizeof(*keys));

  return pbl_bt_prf_store_get_pairing(&keys->peer, &keys->our, name);
}

struct others {
  const ble_addr_t *keep;
  ble_addr_t addrs[MYNEWT_VAL(BLE_STORE_MAX_BONDS)];
  size_t count;
  size_t keep_others;
};

static void prv_collect_others_cb(const struct pbl_bt_bond_info *info, void *user_data) {
  struct others *others = user_data;

  if (ble_addr_cmp(&info->addr, others->keep) == 0) {
    return;
  }
  // Keep up to max_phones bonds in total: the kept one plus the first others
  // enumerated. The rest are stale and deleted.
  if (others->keep_others > 0U) {
    others->keep_others--;
    return;
  }
  if (others->count < PBL_ARRAY_SIZE(others->addrs)) {
    others->addrs[others->count++] = info->addr;
  }
}

static void prv_delete_others(const ble_addr_t *keep) {
  const uint8_t max_phones = pbl_bt_get_max_phones();
  struct others others = {
    .keep = keep,
    .keep_others = (max_phones > 0U) ? (size_t)(max_phones - 1U) : 0U,
  };

  pbl_bt_foreach_bond(prv_collect_others_cb, &others);

  for (size_t i = 0U; i < others.count; i++) {
    PBL_LOG_INFO("Removing stale BLE bonding (max %u)", max_phones);
    (void)pbl_bt_unpair(&others.addrs[i]);
  }
}

struct first_bond {
  ble_addr_t addr;
  bool found;
};

static void prv_first_bond_cb(const struct pbl_bt_bond_info *info, void *user_data) {
  struct first_bond *first = user_data;

  if (!first->found) {
    first->addr = info->addr;
    first->found = true;
  }
}

// The stack's store shares its bond with the PRF store: that is the one kept.
void bt_bonding_init(void) {
  struct first_bond first = {};
  struct pbl_bt_bond_keys keys;
  int ret;

  ret = prv_get_prf_pairing(&keys, nullptr);
  if (ret != 0 && ret != -ENOENT) {
    // Which bond to keep is not known
    PBL_LOG_ERR("Could not read the pairing of the PRF store: %d", ret);
    return;
  }

  if (ret == 0 && pbl_bt_bond_get(&keys.peer.peer_addr, nullptr) == 0) {
    prv_delete_others(&keys.peer.peer_addr);
    return;
  }

  pbl_bt_foreach_bond(prv_first_bond_cb, &first);
  if (first.found) {
    prv_delete_others(&first.addr);
  }
}

static int prv_get_stored_root_keys(uint8_t keys[][PBL_BT_PRF_STORE_KEY_SIZE]) {
  int ret;

  for (size_t i = 0U; i < PBL_BT_PRF_STORE_ROOT_KEY_NUM; i++) {
    ret = pbl_bt_prf_store_get_root_key(i, keys[i]);
    if (ret != 0) {
      return ret;
    }
  }

  return 0;
}

int bt_bonding_get_root_keys(uint8_t keys[][PBL_BT_PRF_STORE_KEY_SIZE]) {
  int ret;

  // Keys that could not be read are not replaced: the bond is made with them
  ret = prv_get_stored_root_keys(keys);
  if (ret != -ENOENT) {
    return ret;
  }

  for (size_t i = 0U; i < PBL_BT_PRF_STORE_ROOT_KEY_NUM; i++) {
    if (pbl_rng_read(RNG, keys[i], sizeof(keys[i])) != 0) {
      return -EIO;
    }
  }

  // They still serve until the next boot.
  if (pbl_bt_prf_store_set_root_keys(keys) != 0) {
    PBL_LOG_ERR("Could not store the root keys");
  }

  return 0;
}

// The PRF store holds one pairing and its name, shared with the recovery firmware. The name
// of each bonded peer is kept in the Bluetooth settings file instead, one record per identity
// address, so every phone has its name stored.
// The same file the firmware's Bluetooth settings live in (bt_settings.c).
#define PEER_NAME_FILE_NAME "/bt_settings"
#define PEER_NAME_FILE_SIZE PBL_KIB(1)

// The key of a peer's name: the prefix, then its identity address. It cannot collide with the
// string keys of the file ("airplane", "handsfree", "max_phones").
struct peer_name_key {
  char prefix[9];
  ble_addr_t addr;
};

static PBL_MUTEX_DEFINE(s_peer_name_mutex);

static struct peer_name_key prv_peer_name_key(const ble_addr_t *addr) {
  struct peer_name_key key = {
    .prefix = "peer_name",
    .addr = *addr,
  };

  return key;
}

static bool prv_get_stored_peer_name(const ble_addr_t *addr, char *name) {
  const struct peer_name_key key = prv_peer_name_key(addr);
  struct pbl_settings_file file;
  bool found = false;

  memset(name, 0, PBL_BT_DEVICE_NAME_BUFFER_SIZE);

  pbl_mutex_lock(&s_peer_name_mutex, PBL_FOREVER);
  if (pbl_settings_open(&file, PEER_NAME_FILE_NAME, PEER_NAME_FILE_SIZE) == 0) {
    found = pbl_settings_get(&file, &key, sizeof(key), name, PBL_BT_DEVICE_NAME_BUFFER_SIZE) == 0;
    pbl_settings_close(&file);
  }
  pbl_mutex_unlock(&s_peer_name_mutex);

  name[PBL_BT_DEVICE_NAME_BUFFER_SIZE - 1] = '\0';
  return found && name[0] != '\0';
}

static void prv_set_stored_peer_name(const ble_addr_t *addr, const char *name) {
  const struct peer_name_key key = prv_peer_name_key(addr);
  char value[PBL_BT_DEVICE_NAME_BUFFER_SIZE] = {};
  char stored[PBL_BT_DEVICE_NAME_BUFFER_SIZE] = {};
  struct pbl_settings_file file;
  int ret;

  strncpy(value, name, sizeof(value) - 1);

  pbl_mutex_lock(&s_peer_name_mutex, PBL_FOREVER);
  ret = pbl_settings_open(&file, PEER_NAME_FILE_NAME, PEER_NAME_FILE_SIZE);
  if (ret == 0) {
    // The name is read again on every connection: only write a change.
    if (pbl_settings_get(&file, &key, sizeof(key), stored, sizeof(stored)) != 0 ||
        memcmp(stored, value, sizeof(value)) != 0) {
      ret = pbl_settings_set(&file, &key, sizeof(key), value, sizeof(value));
    }
    pbl_settings_close(&file);
  }
  pbl_mutex_unlock(&s_peer_name_mutex);

  if (ret != 0) {
    PBL_LOG_ERR("Could not store the peer name (%d)", ret);
  }
}

static void prv_delete_stored_peer_name(const ble_addr_t *addr) {
  const struct peer_name_key key = prv_peer_name_key(addr);
  struct pbl_settings_file file;
  int ret;

  pbl_mutex_lock(&s_peer_name_mutex, PBL_FOREVER);
  ret = pbl_settings_open(&file, PEER_NAME_FILE_NAME, PEER_NAME_FILE_SIZE);
  if (ret == 0) {
    ret = pbl_settings_delete(&file, &key, sizeof(key));
    pbl_settings_close(&file);
  }
  pbl_mutex_unlock(&s_peer_name_mutex);

  if (ret != 0) {
    PBL_LOG_ERR("Could not delete the peer name (%d)", ret);
  }
}

bool bt_bonding_get_peer_name(const ble_addr_t *addr, char *name) {
  struct pbl_bt_bond_keys stored;

  // The PRF store keeps its pairing after the bond is deleted: only a bonded
  // peer has a name.
  if (pbl_bt_bond_get(addr, nullptr) != 0) {
    return false;
  }

  if (prv_get_stored_peer_name(addr, name)) {
    return true;
  }

  // Names kept before each bond had its own are only in the PRF store.
  return prv_get_prf_pairing(&stored, name) == 0 &&
         ble_addr_cmp(&stored.peer.peer_addr, addr) == 0 && name[0] != '\0';
}

void bt_bonding_set_peer_name(const ble_addr_t *addr, const char *name) {
  char stored_name[PBL_BT_DEVICE_NAME_BUFFER_SIZE];
  struct pbl_bt_bond_keys stored;

  if (name == nullptr || name[0] == '\0') {
    return;
  }

  prv_set_stored_peer_name(addr, name);

  // The recovery firmware reads the name of its pairing from the PRF store.
  if (prv_get_prf_pairing(&stored, stored_name) != 0 ||
      ble_addr_cmp(&stored.peer.peer_addr, addr) != 0 ||
      strncmp(stored_name, name, sizeof(stored_name)) == 0) {
    return;
  }

  (void)pbl_bt_prf_store_set_pairing_name(name);
}

static void prv_bond_added(const struct pbl_bt_bond_info *info) {
  prv_delete_others(&info->addr);

  if (!bt_ctl_is_bluetooth_running()) {
    return;
  }

  bt_link_handle_bond_added();
  bt_advertising_set_reconnectable(true);
  bt_pairability_update_due_to_bonding_change();
}

static void prv_bond_deleted(const ble_addr_t *addr) {
  // The peer paired again since.
  if (pbl_bt_bond_get(addr, nullptr) == 0) {
    return;
  }

  prv_delete_stored_peer_name(addr);

#ifdef CONFIG_SERVICE_BLUETOOTH_HANDSFREE
  bt_handsfree_handle_bond_deleted(addr->val);
#endif

  if (!bt_ctl_is_bluetooth_running()) {
    return;
  }

  bt_link_handle_bond_deleted();
  bt_advertising_set_reconnectable(pbl_bt_bond_count() > 0);
  bt_pairability_update_due_to_bonding_change();
}

PBL_BT_BOND_LISTENER_DEFINE(bonding, .added = prv_bond_added, .deleted = prv_bond_deleted);

struct pairing_index {
  const ble_addr_t *addr;
  int index;
  int count;
};

static void prv_pairing_index_cb(const struct pbl_bt_bond_info *info, void *user_data) {
  struct pairing_index *search = user_data;

  if (search->index < 0 && ble_addr_cmp(&info->addr, search->addr) == 0) {
    search->index = search->count;
  }
  search->count++;
}

int bt_bonding_get_pairing_index(const ble_addr_t *addr) {
  struct pairing_index search = {
    .addr = addr,
    .index = -1,
  };

  if (addr == nullptr) {
    return -1;
  }
  pbl_bt_foreach_bond(prv_pairing_index_cb, &search);
  return search.index;
}

const char *bt_bonding_get_connection_marker_prefix(const ble_addr_t *addr) {
  switch (bt_bonding_get_pairing_index(addr)) {
    case 0:
      return "(1) ";
    case 1:
      return "(2) ";
    default:
      return "";
  }
}
