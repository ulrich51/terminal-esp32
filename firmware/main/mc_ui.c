#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "lvgl.h"
#include "app_weather.h"
#include "mc_ui.h"
#include "ui_theme.h"

static lv_obj_t *s_status_label;
static lv_obj_t *s_widgets_row;
static lv_obj_t *s_grid;
static lv_obj_t *s_footer_label;
static lv_obj_t *s_error_banner;
static lv_obj_t *s_overlay; // vue détail, NULL si fermée

// Copie des dernières tuiles reçues : le résumé du poll est réécrit toutes
// les 15 s, les callbacks LVGL ne doivent pas pointer dedans.
static mc_pinned_tile_t s_tiles[MC_MAX_PINNED];
static void (*s_on_rescan)(void);
static void (*s_on_weather)(void);
static lv_obj_t *s_weather_icon;
static lv_obj_t *s_weather_temp;
static lv_obj_t *s_weather_city;

static void make_weather_widget(lv_obj_t *parent);

static lv_color_t status_color(const char *status)
{
    if (strcmp(status, "ACTIF") == 0) return COLOR_ACTIF;
    if (strcmp(status, "RALENTI") == 0) return COLOR_RALENTI;
    return COLOR_DORMANT;
}

static void rescan_clicked(lv_event_t *e)
{
    ESP_LOGI("mc_ui", "Tap : rescan");
    mc_ui_show_notice("rescan...");
    if (s_on_rescan) s_on_rescan();
}

static void overlay_close(lv_event_t *e)
{
    if (s_overlay) {
        lv_obj_delete_async(s_overlay);
        s_overlay = NULL;
    }
}

// Vue détail plein écran sur la couche supérieure : elle survit au
// rafraîchissement de la grille. Tap n'importe où pour fermer.
static void tile_clicked(lv_event_t *e)
{
    if (s_overlay) return;
    const mc_pinned_tile_t *tile = &s_tiles[(int)(intptr_t)lv_event_get_user_data(e)];

    ESP_LOGI("mc_ui", "Tap : detail %s", tile->name);

    s_overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_overlay, COLOR_PANEL, 0);
    lv_obj_set_style_border_color(s_overlay, COLOR_CYAN, 0);
    lv_obj_set_style_border_width(s_overlay, 2, 0);
    lv_obj_set_style_radius(s_overlay, 0, 0);
    lv_obj_set_style_pad_all(s_overlay, 20, 0);
    lv_obj_set_style_pad_gap(s_overlay, 12, 0);
    lv_obj_set_flex_flow(s_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_add_event_cb(s_overlay, overlay_close, LV_EVENT_SHORT_CLICKED, NULL);

    ui_label(s_overlay, tile->name, COLOR_CYAN, &lv_font_montserrat_32);
    char line[64];
    snprintf(line, sizeof(line), "%s - %s", tile->category, tile->status);
    ui_label(s_overlay, line, status_color(tile->status), &lv_font_montserrat_16);
    ui_label(s_overlay, tile->description[0] ? tile->description : "Pas de description.",
             COLOR_TEXT, &lv_font_montserrat_16);
    if (tile->last_commit_date[0]) {
        snprintf(line, sizeof(line), "Dernier commit : %s", tile->last_commit_date);
        ui_label(s_overlay, line, COLOR_CYAN, &lv_font_montserrat_14);
        ui_label(s_overlay, tile->last_commit_message, COLOR_TEXT, &lv_font_montserrat_14);
    }
    ui_label(s_overlay, "Toucher pour fermer", COLOR_DORMANT, &lv_font_montserrat_14);
}

void mc_ui_build(lv_obj_t *page, void (*on_rescan)(void), void (*on_weather)(void))
{
    s_on_rescan = on_rescan;
    s_on_weather = on_weather;
    lv_obj_set_style_pad_all(page, 12, 0);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    // Bandeau : état de la connexion et bouton rescan.
    lv_obj_t *topbar = lv_obj_create(page);
    lv_obj_remove_style_all(topbar);
    lv_obj_set_size(topbar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(topbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(topbar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_status_label = lv_label_create(topbar);
    lv_label_set_text(s_status_label, "connexion...");
    lv_obj_set_style_text_color(s_status_label, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(s_status_label, &lv_font_montserrat_14, 0);

    lv_obj_t *rescan = lv_button_create(topbar);
    lv_obj_set_style_bg_color(rescan, COLOR_PANEL, 0);
    lv_obj_set_style_border_color(rescan, COLOR_CYAN, 0);
    lv_obj_set_style_border_width(rescan, 1, 0);
    lv_obj_set_ext_click_area(rescan, 10);
    lv_obj_add_event_cb(rescan, rescan_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_t *rescan_icon = lv_label_create(rescan);
    lv_label_set_text(rescan_icon, LV_SYMBOL_REFRESH);
    lv_obj_set_style_text_color(rescan_icon, COLOR_CYAN, 0);

    // Ligne des widgets dédiés kiosk (ex. météo) — vide/masquée tant
    // qu'aucun widget n'est activé dans TERMINAL ESP32.
    s_widgets_row = lv_obj_create(page);
    lv_obj_remove_style_all(s_widgets_row);
    lv_obj_set_size(s_widgets_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_widgets_row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_top(s_widgets_row, 8, 0);
    lv_obj_set_style_pad_gap(s_widgets_row, 10, 0);
    lv_obj_add_flag(s_widgets_row, LV_OBJ_FLAG_HIDDEN);
    make_weather_widget(s_widgets_row);

    // Grille des tuiles épinglées, même esprit que .master-tile.
    s_grid = lv_obj_create(page);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_size(s_grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(s_grid, 1);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_top(s_grid, 10, 0);
    lv_obj_set_style_pad_gap(s_grid, 10, 0);

    // Pied de page : version du firmware (permet de vérifier une MAJ OTA).
    s_footer_label = lv_label_create(page);
    lv_label_set_text_fmt(s_footer_label, "v%s", esp_app_get_description()->version);
    lv_obj_set_style_text_color(s_footer_label, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(s_footer_label, &lv_font_montserrat_14, 0);

    s_error_banner = lv_label_create(page);
    lv_label_set_text(s_error_banner, "");
    lv_obj_set_style_text_color(s_error_banner, lv_color_hex(0xef4444), 0);
    lv_obj_set_style_text_font(s_error_banner, &lv_font_montserrat_16, 0);
    lv_obj_add_flag(s_error_banner, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *make_tile(lv_obj_t *parent, int index)
{
    const mc_pinned_tile_t *tile = &s_tiles[index];
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 180, 100);
    lv_obj_set_style_bg_color(card, COLOR_PANEL, 0);
    lv_obj_set_style_border_color(card, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 0, 0);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    ui_brackets(card, 12, -6);

    lv_obj_t *name = lv_label_create(card);
    lv_label_set_text(name, tile->name);
    lv_label_set_long_mode(name, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_width(name, LV_PCT(100));
    lv_obj_set_style_text_color(name, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(name, &lv_font_montserrat_16, 0);

    lv_obj_t *category = lv_label_create(card);
    lv_label_set_text(category, tile->category);
    lv_obj_set_style_text_color(category, COLOR_CYAN, 0);
    lv_obj_set_style_text_font(category, &lv_font_montserrat_14, 0);

    lv_obj_t *dot = lv_obj_create(card);
    lv_obj_set_size(dot, 10, 10);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, status_color(tile->status), 0);
    lv_obj_set_style_border_width(dot, 0, 0);
    lv_obj_clear_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE); // sinon le point capte le tap

    // SHORT_CLICKED : un glissement pour faire défiler la grille n'ouvre rien.
    lv_obj_add_event_cb(card, tile_clicked, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)index);

    return card;
}

static void weather_clicked(lv_event_t *e)
{
    if (s_on_weather) s_on_weather();
}

// Widget météo créé une seule fois puis mis à jour sur place : le recréer à
// chaque poll annulerait un tap en cours.
static void make_weather_widget(lv_obj_t *parent)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 210, 62);
    lv_obj_set_style_bg_color(card, COLOR_PANEL, 0);
    lv_obj_set_style_bg_color(card, COLOR_BORDER, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(card, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 0, 0);
    lv_obj_set_style_pad_all(card, 8, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(card, 10, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(card, weather_clicked, LV_EVENT_SHORT_CLICKED, NULL);
    ui_brackets(card, 10, -5);

    s_weather_icon = lv_image_create(card);

    lv_obj_t *text_col = lv_obj_create(card);
    lv_obj_remove_style_all(text_col);
    lv_obj_set_size(text_col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(text_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(text_col, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    s_weather_temp = lv_label_create(text_col);
    lv_obj_set_style_text_color(s_weather_temp, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(s_weather_temp, &lv_font_montserrat_24, 0);
    s_weather_city = lv_label_create(text_col);
    lv_obj_set_style_text_color(s_weather_city, COLOR_CYAN, 0);
    lv_obj_set_style_text_font(s_weather_city, &lv_font_montserrat_14, 0);
}

void mc_ui_update(const mc_summary_t *summary)
{
    lv_obj_add_flag(s_error_banner, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_status_label, "connecte");

    if (summary->widget_weather_present) {
        lv_image_set_src(s_weather_icon, app_weather_icon(summary->widget_weather_icon, 40));
        lv_label_set_text_fmt(s_weather_temp, "%d°C", summary->widget_weather_temp);
        char city[sizeof(summary->widget_weather_city)];
        ui_ascii(city, sizeof(city), summary->widget_weather_city);
        lv_label_set_text(s_weather_city, city);
        lv_obj_clear_flag(s_widgets_row, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_widgets_row, LV_OBJ_FLAG_HIDDEN);
    }

    // Ne reconstruit la grille que si les tuiles ont changé : sinon le
    // rafraîchissement annulerait un tap en cours et remettrait le défilement
    // en haut.
    static int s_tile_count = -1;
    if (summary->pinned_count != s_tile_count ||
        memcmp(s_tiles, summary->pinned, sizeof(s_tiles)) != 0) {
        s_tile_count = summary->pinned_count;
        memcpy(s_tiles, summary->pinned, sizeof(s_tiles));
        lv_obj_clean(s_grid);
        for (int i = 0; i < s_tile_count; i++) {
            make_tile(s_grid, i);
        }
        if (s_tile_count == 0) {
            lv_obj_t *empty = lv_label_create(s_grid);
            lv_label_set_text(empty, "Aucune tuile epinglee - epingle un projet dans Mission Control.");
            lv_obj_set_style_text_color(empty, COLOR_TEXT, 0);
        }
    }

}

void mc_ui_show_error(const char *message)
{
    lv_label_set_text(s_status_label, "deconnecte");
    lv_label_set_text(s_error_banner, message);
    lv_obj_clear_flag(s_error_banner, LV_OBJ_FLAG_HIDDEN);
}

void mc_ui_show_notice(const char *message)
{
    lv_label_set_text(s_status_label, message);
}
