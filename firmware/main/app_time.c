#include <stdio.h>
#include <time.h>
#include "app_shell.h"
#include "app_time.h"
#include "svc_rtc.h"
#include "svc_settings.h"
#include "ui_theme.h"

#define FIRST_YEAR 2025
#define YEARS 16

enum { HOUR, MINUTE, DAY, MONTH, YEAR, FIELDS };

static lv_obj_t *s_now;
static lv_obj_t *s_ntp;
static lv_obj_t *s_manual;
static lv_obj_t *s_result;
static lv_obj_t *s_rollers[FIELDS];

static void ntp_status(void)
{
    time_t last = svc_rtc_last_sync();
    if (!settings_time_auto()) {
        lv_label_set_text(s_ntp, "NTP desactive : heure manuelle");
    } else if (!last) {
        lv_label_set_text(s_ntp, "NTP : en attente de synchronisation");
    } else {
        struct tm t;
        localtime_r(&last, &t);
        lv_label_set_text_fmt(s_ntp, "NTP : synchronise a %02d:%02d", t.tm_hour, t.tm_min);
    }
}

static void tick(lv_timer_t *timer)
{
    ntp_status();
    if (!svc_rtc_time_valid()) {
        lv_label_set_text(s_now, "Heure non reglee");
        return;
    }
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    lv_label_set_text_fmt(s_now, "%02d/%02d/%04d  %02d:%02d:%02d", t.tm_mday, t.tm_mon + 1,
                          t.tm_year + 1900, t.tm_hour, t.tm_min, t.tm_sec);
}

static void show_manual(bool manual)
{
    if (manual) {
        lv_obj_remove_flag(s_manual, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_manual, LV_OBJ_FLAG_HIDDEN);
    }
}

static void auto_changed(lv_event_t *e)
{
    bool enabled = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    settings_set_time_auto(enabled);
    if (enabled) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(svc_rtc_sntp_start());
    } else {
        svc_rtc_sntp_stop();
    }
    show_manual(!enabled);
}

static void save_clicked(lv_event_t *e)
{
    static const int month_days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int year = FIRST_YEAR + lv_roller_get_selected(s_rollers[YEAR]);
    int month = lv_roller_get_selected(s_rollers[MONTH]);
    int day = lv_roller_get_selected(s_rollers[DAY]) + 1;
    int max = month_days[month] + (month == 1 && year % 4 == 0 ? 1 : 0);
    if (day > max) {
        lv_label_set_text(s_result, "Ce jour n'existe pas dans ce mois.");
        return;
    }
    struct tm t = {
        .tm_hour = lv_roller_get_selected(s_rollers[HOUR]),
        .tm_min = lv_roller_get_selected(s_rollers[MINUTE]),
        .tm_mday = day, .tm_mon = month, .tm_year = year - 1900,
    };
    lv_label_set_text(s_result, svc_rtc_set_local(&t) == ESP_OK
                      ? "Heure enregistree (RTC)." : "Echec de l'ecriture dans la RTC.");
}

static lv_obj_t *roller(lv_obj_t *parent, int first, int count, const char *format, int selected)
{
    static char options[512];
    size_t used = 0;
    for (int i = 0; i < count && used < sizeof(options); i++) {
        if (i) used += snprintf(options + used, sizeof(options) - used, "\n");
        used += snprintf(options + used, sizeof(options) - used, format, first + i);
    }
    lv_obj_t *r = lv_roller_create(parent);
    lv_roller_set_options(r, options, LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(r, 3);
    lv_obj_set_style_text_font(r, &lv_font_montserrat_20, 0);
    lv_obj_set_style_bg_color(r, COLOR_PANEL, 0);
    lv_obj_set_style_border_color(r, COLOR_BORDER, 0);
    lv_obj_set_style_text_color(r, COLOR_TEXT, 0);
    lv_roller_set_selected(r, selected < 0 || selected >= count ? 0 : selected, LV_ANIM_OFF);
    return r;
}

static lv_obj_t *row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(r, 10, 0);
    lv_obj_remove_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    return r;
}

void app_time_open(void)
{
    lv_obj_t *page = shell_open("Date et heure");
    if (!page) return;
    s_now = ui_label(page, "", COLOR_CYAN, &lv_font_montserrat_24);
    s_ntp = ui_label(page, "", COLOR_DORMANT, &lv_font_montserrat_14);

    lv_obj_t *line = row(page);
    lv_obj_t *label = lv_label_create(line);
    lv_label_set_text(label, "Heure automatique (Internet)");
    lv_obj_set_style_text_color(label, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_16, 0);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_t *toggle = lv_switch_create(line);
    if (settings_time_auto()) lv_obj_add_state(toggle, LV_STATE_CHECKED);
    lv_obj_add_event_cb(toggle, auto_changed, LV_EVENT_VALUE_CHANGED, NULL);

    s_manual = lv_obj_create(page);
    lv_obj_remove_style_all(s_manual);
    lv_obj_set_size(s_manual, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_manual, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(s_manual, 8, 0);

    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    lv_obj_t *clock = row(s_manual);
    s_rollers[HOUR] = roller(clock, 0, 24, "%02d h", t.tm_hour);
    s_rollers[MINUTE] = roller(clock, 0, 60, "%02d min", t.tm_min);
    lv_obj_t *date = row(s_manual);
    s_rollers[DAY] = roller(date, 1, 31, "%02d", t.tm_mday - 1);
    s_rollers[MONTH] = roller(date, 1, 12, "%02d", t.tm_mon);
    s_rollers[YEAR] = roller(date, FIRST_YEAR, YEARS, "%d", t.tm_year + 1900 - FIRST_YEAR);
    ui_button(s_manual, LV_SYMBOL_SAVE " Enregistrer", save_clicked, NULL);
    s_result = ui_label(s_manual, "Une heure fausse peut bloquer le tunnel WireGuard.",
                        COLOR_DORMANT, &lv_font_montserrat_14);
    show_manual(!settings_time_auto());

    shell_page_timer(page, tick, 500);
}

void app_time_open_event(lv_event_t *e)
{
    app_time_open();
}
