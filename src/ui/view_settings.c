/* Settings view. Frequency is implied by mode: T1/C1/CT use 868.95 MHz,
 * S1 uses 868.30 MHz — there is no separate frequency picker. */

#include "../app/logger.h"
#include "../app/wmbus_app_i.h"
#include <stdio.h>
#include <string.h>

static const char* k_mode_names[]   = { "T1", "C1", "T+C", "S1" };
static const char* k_filter_names[] = { "All", "Top 10", "Top 5", "Top 3", "Mine" };
static const char* k_sort_names[]   = { "Signal", "Recent", "ID", "Packets" };
static const char* k_module_names[] = { "Auto", "Internal", "External" };

/* "Reset to default" and "Clear meter list" are actions, not values:
 * they follow the settings rows and react to OK. */
#define SETTINGS_RESET_INDEX 5
#define SETTINGS_CLEAR_INDEX 6
#define SETTINGS_EVENT_RESET 1
#define SETTINGS_EVENT_CLEAR 2

/* Settings as they were on entry: saved to SD on exit only if changed. */
static WmbusSettings s_on_enter;

static void on_mode_change(VariableItem* it) {
    WmbusApp* app = variable_item_get_context(it);
    uint8_t i = variable_item_get_current_value_index(it);
    if(i >= WmbusMode_Count) i = 0;
    app->settings.mode    = (WmbusMode)i;
    app->settings.freq_hz = wmbus_settings_freq_for_mode((WmbusMode)i);
    variable_item_set_current_value_text(it, k_mode_names[i]);
}

static void on_filter_change(VariableItem* it) {
    WmbusApp* app = variable_item_get_context(it);
    uint8_t i = variable_item_get_current_value_index(it);
    if(i >= WmbusFilter_Count) i = 0;
    app->settings.filter = (WmbusFilter)i;
    variable_item_set_current_value_text(it, k_filter_names[i]);
}

static void on_sort_change(VariableItem* it) {
    WmbusApp* app = variable_item_get_context(it);
    uint8_t i = variable_item_get_current_value_index(it);
    if(i >= WmbusSort_Count) i = 0;
    app->settings.sort = (WmbusSort)i;
    variable_item_set_current_value_text(it, k_sort_names[i]);
}

static void on_log_change(VariableItem* it) {
    WmbusApp* app = variable_item_get_context(it);
    app->settings.logging = variable_item_get_current_value_index(it) ? true : false;
    wmbus_log_set(app->storage, app->settings.logging);
    variable_item_set_current_value_text(it, app->settings.logging ? "On" : "Off");
}

static void on_module_change(VariableItem* it) {
    WmbusApp* app = variable_item_get_context(it);
    uint8_t i = variable_item_get_current_value_index(it);
    if(i >= WmbusModule_Count) i = 0;
    app->settings.module = (WmbusModuleSetting)i;
    variable_item_set_current_value_text(it, k_module_names[i]);
}

/* The list calls this from inside its own input handler, so the rebuild
 * is left to the scene event. */
static void on_enter_press(void* ctx, uint32_t index) {
    WmbusApp* app = ctx;
    if(index == SETTINGS_RESET_INDEX)
        view_dispatcher_send_custom_event(app->view_dispatcher, SETTINGS_EVENT_RESET);
    else if(index == SETTINGS_CLEAR_INDEX)
        view_dispatcher_send_custom_event(app->view_dispatcher, SETTINGS_EVENT_CLEAR);
}

/* Drop every meter from the table and meters.csv. Pins (favourites.csv)
 * stay, so a pinned meter is pinned again when it is next heard. */
static void clear_meters(WmbusApp* app) {
    furi_mutex_acquire(app->lock, FuriWaitForever);
    memset(app->meters, 0, sizeof(app->meters));
    app->meter_count = 0;
    app->selected = -1;
    furi_mutex_release(app->lock);
    wmbus_meters_clear(app->storage);
}

/* (Re)fill the list from app->settings. */
static void settings_build(WmbusApp* app) {
    variable_item_list_reset(app->var_list);

    VariableItem* it;
    it = variable_item_list_add(app->var_list, "Mode", WmbusMode_Count, on_mode_change, app);
    variable_item_set_current_value_index(it, app->settings.mode);
    variable_item_set_current_value_text(it, k_mode_names[app->settings.mode]);

    /* Top-N filters are useful when 100+ neighbour meters dominate;
     * Mine shows only the meters pinned on the detail Info page. */
    it = variable_item_list_add(app->var_list, "Filter", WmbusFilter_Count,
                                on_filter_change, app);
    variable_item_set_current_value_index(it, app->settings.filter);
    variable_item_set_current_value_text(it, k_filter_names[app->settings.filter]);

    it = variable_item_list_add(app->var_list, "Sort by", WmbusSort_Count,
                                on_sort_change, app);
    variable_item_set_current_value_index(it, app->settings.sort);
    variable_item_set_current_value_text(it, k_sort_names[app->settings.sort]);

    it = variable_item_list_add(app->var_list, "Log to SD", 2, on_log_change, app);
    variable_item_set_current_value_index(it, app->settings.logging ? 1 : 0);
    variable_item_set_current_value_text(it, app->settings.logging ? "On" : "Off");

    it = variable_item_list_add(app->var_list, "Module", WmbusModule_Count,
                                on_module_change, app);
    variable_item_set_current_value_index(it, app->settings.module);
    variable_item_set_current_value_text(it, k_module_names[app->settings.module]);

    variable_item_list_add(app->var_list, "Reset to default", 1, NULL, NULL);
    variable_item_list_add(app->var_list, "Clear meter list", 1, NULL, NULL);
    variable_item_list_set_enter_callback(app->var_list, on_enter_press, app);
}

void wmbus_view_settings_enter(void* ctx) {
    WmbusApp* app = ctx;
    /* Stop the radio so mode changes apply on next start. */
    wmbus_scanning_stop(app);
    s_on_enter = app->settings;
    settings_build(app);
    variable_item_list_set_selected_item(app->var_list, 0);
    view_dispatcher_switch_to_view(app->view_dispatcher, WmbusViewSettings);
}

bool wmbus_view_settings_event(void* ctx, SceneManagerEvent ev) {
    WmbusApp* app = ctx;
    if(ev.type != SceneManagerEventTypeCustom) return false;
    if(ev.event == SETTINGS_EVENT_RESET) {
        wmbus_settings_defaults(&app->settings);
        wmbus_log_set(app->storage, app->settings.logging);
        settings_build(app);
        variable_item_list_set_selected_item(app->var_list, SETTINGS_RESET_INDEX);
        return true;
    }
    if(ev.event == SETTINGS_EVENT_CLEAR) {
        clear_meters(app);
        notification_message(app->notifications, &sequence_single_vibro);
        return true;
    }
    return false;
}

void wmbus_view_settings_exit(void* ctx) {
    WmbusApp* app = ctx;
    variable_item_list_reset(app->var_list);
    const WmbusSettings* s = &app->settings;
    if(s->mode != s_on_enter.mode || s->filter != s_on_enter.filter ||
       s->sort != s_on_enter.sort || s->module != s_on_enter.module ||
       s->show_brand != s_on_enter.show_brand)
        wmbus_settings_save(app->storage, s);
}
