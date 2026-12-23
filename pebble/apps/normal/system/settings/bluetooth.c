/* SPDX-FileCopyrightText: 2024 Google LLC */
/* SPDX-License-Identifier: Apache-2.0 */

#include "bluetooth.h"

#include "remote.h"
#include "window.h"

#include <stdio.h>
#include <string.h>

#include <pbl/bluetooth/bond.h>
#include <pbl/bluetooth/gap.h>
#include <pbl/bluetooth/max_phones.h>
#include <pbl/i18n/i18n.h>
#include <pbl/kernel/assert.h>
#include <pbl/kernel/time.h>
#include <pbl/logging/logging.h>
#include <pbl/util/string.h>
#include <pbl/wire/wire.h>

#include <pebble/applib/app.h>
#include <pebble/applib/app_focus_service.h>
#include <pebble/applib/app_malloc.h>
#include <pebble/applib/graphics/fonts.h>
#include <pebble/applib/graphics/graphics.h>
#include <pebble/applib/graphics/gtypes.h>
#include <pebble/applib/graphics/text.h>
#include <pebble/applib/ui/status_bar_layer.h>
#include <pebble/apps/system/settings/menu.h>
#include <pebble/graphics/fonts/fonts.h>
#include <pebble/services/bluetooth/bluetooth_ctl.h>
#include <pebble/services/bluetooth/advertising.h>
#include <pebble/services/bluetooth/bonding.h>
#include <pebble/services/bluetooth/link.h>
#include <pebble/services/bluetooth/local_id.h>
#include <pebble/services/bluetooth/pairability.h>
#include <pebble/services/notifications/notifications.h>
#include <pebble/services/timeline/item.h>
#include <pebble/shell/normal/app_idle_timeout.h>
#include <pebble/shell/system_theme.h>
#include <pebble/ui/system_icons.h>
#include <pebble/ui/system_ui.h>
#include <pebble/ui/ui.h>
#include <resource/resource_ids.auto.h>

#define HEADER_BUFFER_SIZE 22

#define HINT_VERTICAL_MARGIN_PX (4)

typedef enum SettingsBluetooth {
  SettingsBluetoothAirplaneMode,
  SettingsBluetoothTotal,
} SettingsBluetooth;

enum {
  BluetoothIconIdx,
  BluetoothAltIconIdx,
  AirplaneIconIdx,
  NumIcons,
};

static const uint32_t ICON_RESOURCE_ID[NumIcons] = {
  RESOURCE_ID_SETTINGS_ICON_BLUETOOTH,
  RESOURCE_ID_SETTINGS_ICON_BLUETOOTH_ALT,
  RESOURCE_ID_SETTINGS_ICON_AIRPLANE,
};

typedef enum {
  ToggleStateIdle,
  ToggleStateEnablingBluetooth,
  ToggleStateDisablingBluetooth,
} ToggleState;

typedef struct SettingsBluetoothData {
  SettingsCallbacks callbacks;

  GBitmap icon_heap_bitmap[NumIcons];

  ListNode *remote_list_head;

  char header_buffer[HEADER_BUFFER_SIZE];
  ToggleState toggle_state;
  bool did_enable_pairability;

  struct pbl_wire_subscriber bt_state_subscriber;
  struct pbl_wire_subscriber bt_connection_subscriber;
  struct pbl_wire_subscriber bt_pairing_subscriber;
  struct pbl_wire_subscriber bt_peer_name_subscriber;
} SettingsBluetoothData;

// BT stack interaction stuff
///////////////////////////

static void settings_bluetooth_toggle_airplane_mode(SettingsBluetoothData *data) {
  const bool airplane_mode = bt_ctl_is_airplane_mode_on();
  bt_ctl_set_airplane_mode_async(!airplane_mode);
  data->toggle_state = airplane_mode ? ToggleStateEnablingBluetooth : ToggleStateDisablingBluetooth;
  settings_menu_mark_dirty(SettingsMenuItemBluetooth);
}

static bool is_remote_connected(StoredRemote *remote) {
  return remote->ble.connected;
}

static int remote_comparator(void *remote_data, void *other_data) {
  StoredRemote *remote = remote_data;
  StoredRemote *other = other_data;
  if (is_remote_connected(remote) != is_remote_connected(other)) {
    return is_remote_connected(remote) ? -1 : 1;
  }
  if (pbl_bt_get_max_phones() > 1) {
    int idx_remote = bt_bonding_get_pairing_index(&remote->ble.identity);
    int idx_other = bt_bonding_get_pairing_index(&other->ble.identity);
    if (idx_remote >= 0 && idx_other >= 0 && idx_remote != idx_other) {
      return (idx_remote < idx_other) ? -1 : 1;
    }
  }
  return strncmp(remote->name, other->name, sizeof(remote->name));
}

static void add_remote(SettingsBluetoothData *data, StoredRemote *remote) {
  const bool ascending = false;
  data->remote_list_head =
      list_sorted_add(data->remote_list_head, &remote->list_node, remote_comparator, ascending);
}

static StoredRemote *stored_remote_create(void) {
  StoredRemote *remote = app_malloc_check(sizeof(*remote));
  *remote = (StoredRemote){};
  return remote;
}

static void prv_copy_device_name_with_fallback(StoredRemote *remote, const char *name) {
  if (!name || strlen(name) == 0) {
    pbl_i18n_get_with_buffer("<Untitled>", remote->name, sizeof(remote->name));
  } else {
    strncpy(remote->name, name, sizeof(remote->name));
  }
}

static void prv_add_ble_remote(const struct pbl_bt_bond_info *info, void *context) {
  SettingsBluetoothData *data = (SettingsBluetoothData *)context;
  char name[PBL_BT_DEVICE_NAME_BUFFER_SIZE];

  StoredRemote *remote = stored_remote_create();
  remote->ble.identity = info->addr;
  prv_copy_device_name_with_fallback(remote,
                                     bt_bonding_get_peer_name(&info->addr, name) ? name : nullptr);

  remote->ble.connected = bt_link_is_connected_to(&info->addr);
  if (remote->ble.connected && (!bt_bonding_get_peer_name(&info->addr, name) || name[0] == '\0')) {
    // Fall back to the live connection's device name if it is not stored yet.
    bt_link_copy_peer_name_for(&info->addr, name, sizeof(name));
    prv_copy_device_name_with_fallback(remote, name);
  }


  add_remote(data, remote);
}

static void prv_add_ble_remotes(SettingsBluetoothData *data) {
  pbl_bt_foreach_bond(prv_add_ble_remote, data);

}

static void prv_clear_remote_list(SettingsBluetoothData *data) {
  while (data->remote_list_head) {
    StoredRemote *remote = (StoredRemote *)data->remote_list_head;
    data->remote_list_head = list_pop_head(&remote->list_node);
    app_free(remote);
  }
}

static void prv_reload_remote_list(SettingsBluetoothData *data) {
  prv_clear_remote_list(data);
  prv_add_ble_remotes(data);
}

static void settings_bluetooth_update_remotes_private(SettingsBluetoothData *data) {
  prv_reload_remote_list(data);

  if (!data->remote_list_head) {
    strncpy(data->header_buffer, pbl_i18n_get("Pairing Instructions", data), HEADER_BUFFER_SIZE);
  } else {
    const unsigned int num_remotes = list_count(data->remote_list_head);
    snprintf(data->header_buffer, HEADER_BUFFER_SIZE,
             (num_remotes != 1) ? pbl_i18n_get("%u Paired Phones", data)
                                : pbl_i18n_get("%u Paired Phone", data),
             num_remotes);
  }
}

void settings_bluetooth_update_remotes(SettingsBluetoothData *data) {
  settings_bluetooth_update_remotes_private(data);
  settings_menu_reload_data(SettingsMenuItemBluetooth);
}

//////////

static SettingsBluetoothData *s_bluetooth_data;


// Enable pairability while fewer than max_phones are paired, so another phone
// can pair; release it once the limit is reached.
static void prv_update_pairability(SettingsBluetoothData *data) {
  const unsigned int num_remotes = list_count(data->remote_list_head);
  const uint8_t max_phones = pbl_bt_get_max_phones();

  if (num_remotes < max_phones && !data->did_enable_pairability) {
    bt_pairability_use();
    data->did_enable_pairability = true;
    PBL_LOG_INFO("Enabled advertising - fewer than max_phones paired");
  } else if (num_remotes >= max_phones && data->did_enable_pairability) {
    bt_pairability_release();
    data->did_enable_pairability = false;
    PBL_LOG_INFO("Disabled advertising - max_phones paired");
  }
}

static void prv_remotes_changed(void *data, void *context) {
  SettingsBluetoothData *settings_data = context;

  settings_bluetooth_update_remotes_private(settings_data);
  prv_update_pairability(settings_data);
  settings_menu_reload_data(SettingsMenuItemBluetooth);
}

static void prv_bt_connection_changed(void *data, void *context) {
  // If BT Settings is open, update BLE device name upon connecting device:
  if ((bool)(uintptr_t)data) {
    // iOS seems to respond with 0x0E (Unlikely Error) when performing this request while
    // the encryption set up is going on. For non-bonded devices it will work fine though.
    bt_link_read_peer_name();
  }
  prv_remotes_changed(data, context);
}

static void prv_bt_state_changed(void *data, void *context) {
  SettingsBluetoothData *settings_data = context;

  settings_data->toggle_state = ToggleStateIdle;
  settings_menu_reload_data(SettingsMenuItemBluetooth);
}

// UI Stuff
/////////////////////////////
// Menu Layer Callbacks
/////////////////////////////
//-- Address
//   ...
//|  Airplane Mode: Off
//-- Paired Devices
//|  Device Name
//   Connected
//|  Device Name
//

#if PBL_RECT
static void prv_draw_stored_remote_item_rect(GContext *ctx, const Layer *cell_layer,
                                             const char *remote_name, const char *connected_string,
                                             const char *le_string, int phone_idx) {
  if (le_string) {
    GRect box = cell_layer->bounds;
    box.size.w -= 5;
    box.origin.y += 20;
    box.size.h = 24;

    graphics_draw_text(ctx, le_string, fonts_get_system_font(FONT_KEY_GOTHIC_18), box,
                       GTextOverflowModeFill, GTextAlignmentRight, nullptr);
  }

  const bool has_indicator = (phone_idx >= 0 && connected_string && connected_string[0] != '\0');
  menu_cell_basic_draw(ctx, cell_layer, remote_name, has_indicator ? "" : connected_string, nullptr);

  if (has_indicator) {
    const GFont title_font = system_theme_get_font_for_default_size(TextStyleFont_MenuCellTitle);
    const int16_t title_height = fonts_get_font_height(title_font);
    const GFont subtitle_font =
        system_theme_get_font_for_default_size(TextStyleFont_MenuCellSubtitle);
    const int16_t subtitle_height = fonts_get_font_height(subtitle_font);
    const int16_t full_height = title_height + subtitle_height + 10;
    const int horizontal_margin = menu_cell_basic_horizontal_inset();
    const int vertical_margin = (cell_layer->bounds.size.h - full_height) / 2;

    GRect sub_box = cell_layer->bounds;
    sub_box.origin.x += horizontal_margin;
    sub_box.origin.y += vertical_margin + title_height;
    sub_box.size.w -= horizontal_margin;
    sub_box.size.h = subtitle_height + 4;

    const bool is_highlighted = menu_cell_layer_is_highlighted(cell_layer);
    const GColor text_color = is_highlighted ? GColorWhite : GColorBlack;
    GColor indicator_color = is_highlighted ? GColorWhite : GColorBlack;
#if PBL_COLOR
    if (!is_highlighted) {
      indicator_color = GColorDarkGray;
    }
#endif
    graphics_context_set_text_color(ctx, text_color);
    graphics_context_set_fill_color(ctx, indicator_color);

    const int16_t pip_x = sub_box.origin.x;
    const int16_t pip_cy = sub_box.origin.y + (subtitle_height / 2);

    if (phone_idx == 0) {
      // Phone 1: single vertical pip / dot
      const GRect pip = GRect(pip_x, pip_cy - 1, 2, 3);
      graphics_fill_rect(ctx, &pip);
    } else if (phone_idx == 1) {
      // Phone 2: two vertical pips / dots
      const GRect pip1 = GRect(pip_x, pip_cy - 4, 2, 3);
      const GRect pip2 = GRect(pip_x, pip_cy + 1, 2, 3);
      graphics_fill_rect(ctx, &pip1);
      graphics_fill_rect(ctx, &pip2);
    }

    sub_box.origin.x += 7;
    sub_box.size.w -= 7;
    graphics_draw_text(ctx, connected_string, subtitle_font, sub_box,
                       GTextOverflowModeWordWrap, GTextAlignmentLeft, nullptr);
  }


}
#endif

#if PBL_ROUND
static void prv_draw_stored_remote_item_round(GContext *ctx, const Layer *cell_layer,
                                              const char *remote_name, const char *connected_string,
                                              const char *le_string, int phone_idx) {
  // The round cell only renders the subtitle for the highlighted row, so only draw the
  // multi-phone indicator pips when the "Connected" text they annotate is actually visible.
  const bool has_indicator = (phone_idx >= 0 && connected_string && connected_string[0] != '\0' &&
                              menu_cell_layer_is_highlighted(cell_layer));
  menu_cell_basic_draw(ctx, cell_layer, remote_name, connected_string, nullptr);

  if (has_indicator) {
    const GFont title_font = system_theme_get_font(TextStyleFont_MenuCellTitle);
    const int16_t title_height = fonts_get_font_height(title_font);
    const GFont subtitle_font = system_theme_get_font(TextStyleFont_MenuCellSubtitle);
    const int16_t subtitle_height = fonts_get_font_height(subtitle_font);

    // Match the one-column round cell layout: the title + subtitle block is vertically
    // centered and the subtitle text is horizontally centered in the cell.
    const int16_t subtitle_y =
        (cell_layer->bounds.size.h - title_height - subtitle_height) / 2 + title_height;
    const GRect measure_box = GRect(0, 0, cell_layer->bounds.size.w, subtitle_height);
    const int16_t text_w = app_graphics_text_layout_get_content_size(
                               connected_string, subtitle_font, measure_box,
                               GTextOverflowModeFill, GTextAlignmentCenter)
                               .w;
    const int16_t pip_x = cell_layer->bounds.size.w / 2 - text_w / 2 - 6;
    // Same visual-centering tweak as the rect renderer: glyphs sit on the baseline near
    // the bottom of the line box.
    const int16_t pip_cy = subtitle_y + subtitle_height - (subtitle_height * 7 / 24);

    const bool is_highlighted = menu_cell_layer_is_highlighted(cell_layer);
    GColor indicator_color = is_highlighted ? GColorWhite : GColorBlack;
#if PBL_COLOR
    if (!is_highlighted) {
      indicator_color = GColorDarkGray;
    }
#endif
    graphics_context_set_fill_color(ctx, indicator_color);

    if (phone_idx == 0) {
      // Phone 1: single dot
      const GRect pip = GRect(pip_x, pip_cy - 1, 2, 3);
      graphics_fill_rect(ctx, &pip);
    } else if (phone_idx == 1) {
      // Phone 2: two dots
      const GRect pip1 = GRect(pip_x, pip_cy - 4, 2, 3);
      const GRect pip2 = GRect(pip_x, pip_cy + 1, 2, 3);
      graphics_fill_rect(ctx, &pip1);
      graphics_fill_rect(ctx, &pip2);
    }
  }
}
#endif // PBL_ROUND

static void draw_stored_remote_item(GContext *ctx, const Layer *cell_layer, uint16_t device_index,
                                    SettingsBluetoothData *data) {
  const uint32_t num_remotes = list_count(data->remote_list_head);
  PBL_ASSERT(device_index < num_remotes, "Got index %" PRId16 " only have %" PRId32, device_index,
             num_remotes);
  StoredRemote *remote = (StoredRemote *)list_get_at(data->remote_list_head, device_index);
  bool connected = is_remote_connected(remote);

  const char *le_string = nullptr;

  const char *connected_string =
      connected ? pbl_i18n_get("Connected", data) : PBL_IF_RECT_ELSE("", nullptr);

  // Add ellipsis if the name might have been cut off by the mobile
  const char ellipsis[] = PBL_UTF8_ELLIPSIS;
  const size_t max_name_size = PBL_BT_DEVICE_NAME_BUFFER_SIZE - 2;
  const size_t name_size = strnlen(remote->name, PBL_BT_DEVICE_NAME_BUFFER_SIZE);
  char *remote_name = app_zalloc_check(max_name_size + sizeof(ellipsis));
  strncpy(remote_name, remote->name, max_name_size);
  if (name_size > max_name_size) {
    const size_t ellipsis_start_offset = pbl_utf8_get_size_truncate(remote_name, max_name_size);
    strncpy(&remote_name[ellipsis_start_offset], ellipsis, sizeof(ellipsis));
  }

  int phone_idx = -1;
  if (connected && (pbl_bt_get_max_phones() > 1)) {
    phone_idx = bt_bonding_get_pairing_index(&remote->ble.identity);
    if (phone_idx < 0) {
      phone_idx = (int)device_index;
    }
  }

  PBL_IF_RECT_ELSE(prv_draw_stored_remote_item_rect, prv_draw_stored_remote_item_round)(
      ctx, cell_layer, remote_name, connected_string, le_string, phone_idx);

  app_free(remote_name);
}

#if PBL_RECT
static int16_t prv_get_row_base_height(SettingsBluetoothData *data, uint16_t row) {
  int16_t height = menu_cell_basic_cell_height();
  return height;
}

static const char *prv_get_hint(SettingsBluetoothData *data) {
  const unsigned int num_remotes = list_count(data->remote_list_head);
  if (num_remotes > 0U) {
    if (num_remotes < pbl_bt_get_max_phones()) {
      return pbl_i18n_get("Open the Pebble app on another phone to connect.", data);
    }
    return pbl_i18n_get(num_remotes == 1U ? "Forget this device to pair a new device."
                                          : "Forget a device to pair a new device.",
                        data);
  }
  if (bt_ctl_is_airplane_mode_on()) {
    return pbl_i18n_get("Disable Airplane Mode to connect.", data);
  }
  return pbl_i18n_get("Open the Pebble app on your phone to connect.", data);
}

static GRect prv_get_hint_box(void) {
  const int16_t horizontal_inset = menu_cell_basic_horizontal_inset() * 3;
  return GRect(horizontal_inset, HINT_VERTICAL_MARGIN_PX, PBL_DISPLAY_WIDTH - horizontal_inset * 2,
               PBL_DISPLAY_HEIGHT);
}

static int16_t prv_get_hint_height_for_font(SettingsBluetoothData *data, GFont font) {
  const GSize size = graphics_text_layout_get_max_used_size(
      graphics_context_get_current_context(), prv_get_hint(data), font, prv_get_hint_box(),
      GTextOverflowModeWordWrap, GTextAlignmentCenter, nullptr);
  return size.h + HINT_VERTICAL_MARGIN_PX * 2;
}

static int16_t prv_get_hint_height(SettingsBluetoothData *data, uint16_t row, GFont *font) {
  if (row != list_count(data->remote_list_head) + 1) {
    return 0;
  }
  const int16_t max_height =
      PBL_DISPLAY_HEIGHT - STATUS_BAR_LAYER_HEIGHT - prv_get_row_base_height(data, row);
  *font = system_theme_get_font(TextStyleFont_MenuCellSubtitle);
  int16_t height = prv_get_hint_height_for_font(data, *font);
  if (height > max_height) {
    *font = system_theme_get_font_for_default_size(TextStyleFont_MenuCellSubtitle);
    height = prv_get_hint_height_for_font(data, *font);
  }
  return height;
}

static void prv_draw_hint(GContext *ctx, SettingsBluetoothData *data, const GRect *cell_bounds,
                          int16_t hint_height, GFont font) {
  const GRect hint_bounds = GRect(cell_bounds->origin.x, cell_bounds->size.h - hint_height,
                                  cell_bounds->size.w, hint_height);
  graphics_context_set_fill_color(ctx, system_theme_get_bg_color());
  graphics_fill_rect(ctx, &hint_bounds);

  GRect box = prv_get_hint_box();
  box.origin.y += hint_bounds.origin.y;
  box.size.h = hint_height;
  graphics_context_set_text_color(ctx, system_theme_get_fg_color());
  graphics_draw_text(ctx, prv_get_hint(data), font, box, GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, nullptr);
}
#endif

static void prv_send_test_notification(uint8_t phone_idx, const char *app_name,
                                       const char *title, const char *body) {
  AttributeList attr_list = {};
  attribute_list_add_cstring(&attr_list, AttributeIdAppName, app_name);
  attribute_list_add_cstring(&attr_list, AttributeIdTitle, title);
  attribute_list_add_cstring(&attr_list, AttributeIdBody, body);

  AttributeList dismiss_attr = {};
  attribute_list_add_cstring(&dismiss_attr, AttributeIdTitle, "Dismiss");
  TimelineItemActionGroup action_group = {
    .num_actions = 1,
    .actions = (TimelineItemAction[]){
      { .id = 0, .type = TimelineItemActionTypeDismiss, .attr_list = dismiss_attr },
    },
  };

  TimelineItem *item = timeline_item_create_with_attributes(
      pbl_realtime(), 0, TimelineItemTypeNotification, LayoutIdNotification, &attr_list,
      &action_group);
  attribute_list_destroy_list(&attr_list);
  attribute_list_destroy_list(&dismiss_attr);
  if (item) {
    item->header.phone_idx = phone_idx;
    notifications_add_notification(item);
    timeline_item_destroy(item);
  }
}

static uint16_t prv_num_rows_cb(SettingsCallbacks *context) {
  SettingsBluetoothData *data = (SettingsBluetoothData *)context;
  return list_count(data->remote_list_head) + (pbl_bt_get_max_phones() > 1 ? 4 : 2);
}

static int16_t prv_row_height_cb(SettingsCallbacks *context, uint16_t row, bool is_selected) {
#if PBL_RECT
  SettingsBluetoothData *data = (SettingsBluetoothData *)context;
  GFont hint_font;
  return prv_get_row_base_height(data, row) + prv_get_hint_height(data, row, &hint_font);
#elif PBL_ROUND
  return (is_selected ? MENU_CELL_ROUND_FOCUSED_TALL_CELL_HEIGHT
                      : MENU_CELL_ROUND_UNFOCUSED_SHORT_CELL_HEIGHT);
#else
#endif
}

static void prv_draw_row_cb(SettingsCallbacks *context, GContext *ctx, const Layer *cell_layer,
                            uint16_t row, bool selected) {
  SettingsBluetoothData *data = (SettingsBluetoothData *)context;
#if PBL_RECT
  GFont hint_font = nullptr;
  const int16_t hint_height = prv_get_hint_height(data, row, &hint_font);
  ((Layer *)cell_layer)->bounds.size.h -= hint_height;
#endif
  if (row == 0) {
    char device_name_buffer[PBL_BT_DEVICE_NAME_BUFFER_SIZE];
    const char *subtitle = nullptr;
    const char *title = pbl_i18n_get("Connection", data);
    GBitmap *icon = nullptr;
    if (data->toggle_state == ToggleStateIdle) {
      if (bt_ctl_is_airplane_mode_on()) {
        subtitle = pbl_i18n_get("Airplane Mode", data);
        icon = &data->icon_heap_bitmap[AirplaneIconIdx];
      } else {
        // Always show device name as subtitle
        bt_local_id_copy_device_name(device_name_buffer);
        subtitle = device_name_buffer;
        icon = &data->icon_heap_bitmap[BluetoothIconIdx];
      }
    } else {
      subtitle = (data->toggle_state == ToggleStateDisablingBluetooth)
                     ? pbl_i18n_get("Disabling...", data)
                     : pbl_i18n_get("Enabling...", data);
      icon = &data->icon_heap_bitmap[BluetoothAltIconIdx];
    }

    menu_cell_basic_draw(ctx, cell_layer, title, subtitle, icon);
  } else if (row <= list_count(data->remote_list_head)) {
    const uint16_t device_index = row - 1;
    draw_stored_remote_item(ctx, cell_layer, device_index, data);
  } else if (row == list_count(data->remote_list_head) + 1) {
    // Phones Allowed setting row
    const uint8_t max_phones = pbl_bt_get_max_phones();
    const char *title = pbl_i18n_get("Phones Allowed", data);
    const char *subtitle =
        (max_phones == 1) ? pbl_i18n_get("1 Phone", data) : pbl_i18n_get("2 Phones", data);
    menu_cell_basic_draw(ctx, cell_layer, title, subtitle, nullptr);
  } else if (row == list_count(data->remote_list_head) + 2 && pbl_bt_get_max_phones() > 1) {
    menu_cell_basic_draw(ctx, cell_layer, pbl_i18n_get("Test Phone 1 Alert", data),
                         pbl_i18n_get("Send test notification", data), nullptr);
  } else if (row == list_count(data->remote_list_head) + 3 && pbl_bt_get_max_phones() > 1) {
    menu_cell_basic_draw(ctx, cell_layer, pbl_i18n_get("Test Phone 2 Alert", data),
                         pbl_i18n_get("Send test notification", data), nullptr);
  }
#if PBL_RECT
  ((Layer *)cell_layer)->bounds.size.h += hint_height;
  if (hint_height) {
    prv_draw_hint(ctx, data, &cell_layer->bounds, hint_height, hint_font);
  }
#endif
}

static void prv_select_click_cb(SettingsCallbacks *context, uint16_t row) {
  SettingsBluetoothData *data = (SettingsBluetoothData *)context;
  if (row == 0) {
    settings_bluetooth_toggle_airplane_mode(data);
    return;
  }
  const unsigned int num_remotes = list_count(data->remote_list_head);
  if (row <= num_remotes) {
    prv_reload_remote_list(data);
    StoredRemote *remote = (StoredRemote *)list_get_at(data->remote_list_head, row - 1);
    if (remote) {
      settings_remote_menu_push(data, remote);
    }
    return;
  }
  if (row == num_remotes + 1) {
    // Phones Allowed row: toggle between 1 and 2.
    const uint8_t new_max = (pbl_bt_get_max_phones() == 1) ? 2 : 1;
    pbl_bt_set_max_phones(new_max);
    bt_link_enforce_max_connections();
    prv_update_pairability(data);
    bt_advertising_set_reconnectable(pbl_bt_bond_count() > 0);
    settings_bluetooth_update_remotes(data);
    return;
  }
  if (row == num_remotes + 2 && pbl_bt_get_max_phones() > 1) {
    prv_send_test_notification(0, "Android", "Phone 1", "Message received from Android device.");
    return;
  }
  if (row == num_remotes + 3 && pbl_bt_get_max_phones() > 1) {
    prv_send_test_notification(1, "iPhone", "Phone 2", "Message received from iPhone device.");
    return;
  }
}

static void prv_focus_handler(bool in_focus) {
  if (!in_focus) {
    return;
  }
  if (s_bluetooth_data) {
    settings_bluetooth_update_remotes(s_bluetooth_data);
    prv_update_pairability(s_bluetooth_data);
  } else {
    settings_menu_reload_data(SettingsMenuItemBluetooth);
  }
}

static void prv_expand_cb(SettingsCallbacks *context) {
  SettingsBluetoothData *data = (SettingsBluetoothData *)context;
  s_bluetooth_data = data;

  settings_bluetooth_update_remotes(data);

  // When entering the BT Settings, update device names of all connected devices:
  if (!bt_ctl_is_airplane_mode_on()) {
    bt_link_read_peer_name();
  }

  data->bt_state_subscriber = (struct pbl_wire_subscriber){
    .chan = &bt_state_chan,
    .fn = prv_bt_state_changed,
    .context = data,
  };
  data->bt_connection_subscriber = (struct pbl_wire_subscriber){
    .chan = &bt_connection_chan,
    .fn = prv_bt_connection_changed,
    .context = data,
  };
  data->bt_pairing_subscriber = (struct pbl_wire_subscriber){
    .chan = &bt_pairing_chan,
    .fn = prv_remotes_changed,
    .context = data,
  };
  data->bt_peer_name_subscriber = (struct pbl_wire_subscriber){
    .chan = &bt_peer_name_chan,
    .fn = prv_remotes_changed,
    .context = data,
  };
  data->did_enable_pairability = false;
  prv_update_pairability(data);

  pbl_wire_subscribe(&data->bt_state_subscriber);
  pbl_wire_subscribe(&data->bt_connection_subscriber);
  pbl_wire_subscribe(&data->bt_pairing_subscriber);
  pbl_wire_subscribe(&data->bt_peer_name_subscriber);

  // Reload & redraw after pairing popup
  app_focus_service_subscribe_handlers((AppFocusHandlers){.did_focus = prv_focus_handler});
}

// Turns off services that are part of the bluetooth settings menu such as enabling
// discovery. We don't want to keep these services running longer than necessary because
// they consume a fair amount of power
static void prv_hide_cb(SettingsCallbacks *context) {
  SettingsBluetoothData *data = (SettingsBluetoothData *)context;

  if (data->did_enable_pairability) {
    bt_pairability_release();
    data->did_enable_pairability = false;
  }

  s_bluetooth_data = nullptr;

  pbl_wire_unsubscribe(&data->bt_state_subscriber);
  pbl_wire_unsubscribe(&data->bt_connection_subscriber);
  pbl_wire_unsubscribe(&data->bt_pairing_subscriber);
  pbl_wire_unsubscribe(&data->bt_peer_name_subscriber);

  app_focus_service_unsubscribe();
}

static void prv_deinit_cb(SettingsCallbacks *context) {
  SettingsBluetoothData *data = (SettingsBluetoothData *)context;


  pbl_i18n_free_all(data);

  app_idle_timeout_set_duration(APP_IDLE_TIMEOUT_MENU_MS);

  prv_clear_remote_list(data);
  for (unsigned int idx = 0; idx < NumIcons; ++idx) {
    gbitmap_deinit(&data->icon_heap_bitmap[idx]);
  }
  app_free(data);
}

static Window *prv_init(void) {
  SettingsBluetoothData *data = app_malloc_check(sizeof(SettingsBluetoothData));
  *data = (SettingsBluetoothData){};

  for (unsigned int idx = 0; idx < NumIcons; ++idx) {
    gbitmap_init_with_resource(&data->icon_heap_bitmap[idx], ICON_RESOURCE_ID[idx]);
  }

  data->callbacks = (SettingsCallbacks){
    .deinit = prv_deinit_cb,
    .draw_row = prv_draw_row_cb,
    .select_click = prv_select_click_cb,
    .num_rows = prv_num_rows_cb,
    .row_height = prv_row_height_cb,
    .expand = prv_expand_cb,
    .hide = prv_hide_cb,
  };

  // Pairing from the phone can take a while, give it more time
  app_idle_timeout_set_duration(APP_IDLE_TIMEOUT_BLUETOOTH_MS);

  return settings_window_create(SettingsMenuItemBluetooth, &data->callbacks);
}

const SettingsModuleMetadata *settings_bluetooth_get_info(void) {
  static const SettingsModuleMetadata s_module_info = {
    .name = pbl_i18n_noop("Bluetooth"),
    .init = prv_init,
  };

  return &s_module_info;
}

#undef HEADER_BUFFER_SIZE
