#include <stdio.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_log.h"
#include "lvgl.h"
#include "mc_ui.h"

// Palette reprise de web/style.css (:root) pour rester visuellement
// cohérent avec le dashboard — pas de thème LVGL par défaut.
#define COLOR_BG lv_color_hex(0x05070a)
#define COLOR_PANEL lv_color_hex(0x0b0f16)
#define COLOR_BORDER lv_color_hex(0x2c3a4a)
#define COLOR_CYAN lv_color_hex(0x22d3ee)
#define COLOR_TEXT lv_color_hex(0xd2d6e0)
#define COLOR_ACTIF lv_color_hex(0x4ade80)
#define COLOR_RALENTI lv_color_hex(0xfacc15)
#define COLOR_DORMANT lv_color_hex(0x64748b)

#define COLOR_SUN lv_color_hex(0xfacc15)
#define COLOR_CLOUD lv_color_hex(0x8a94a6)
#define COLOR_RAIN lv_color_hex(0x38bdf8)

static lv_obj_t *s_title_label;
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

static lv_obj_t *add_text(lv_obj_t *parent, const char *text, lv_color_t color, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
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

    add_text(s_overlay, tile->name, COLOR_CYAN, &lv_font_montserrat_32);
    char line[64];
    snprintf(line, sizeof(line), "%s - %s", tile->category, tile->status);
    add_text(s_overlay, line, status_color(tile->status), &lv_font_montserrat_16);
    add_text(s_overlay, tile->description[0] ? tile->description : "Pas de description.",
             COLOR_TEXT, &lv_font_montserrat_16);
    if (tile->last_commit_date[0]) {
        snprintf(line, sizeof(line), "Dernier commit : %s", tile->last_commit_date);
        add_text(s_overlay, line, COLOR_CYAN, &lv_font_montserrat_14);
        add_text(s_overlay, tile->last_commit_message, COLOR_TEXT, &lv_font_montserrat_14);
    }
    add_text(s_overlay, "Toucher pour fermer", COLOR_DORMANT, &lv_font_montserrat_14);
}

void mc_ui_build(void (*on_rescan)(void))
{
    s_on_rescan = on_rescan;
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, COLOR_BG, 0);
    lv_obj_set_style_pad_all(scr, 12, 0);
    lv_obj_set_flex_flow(scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    // Bandeau titre, même esprit que web/index.html .topbar.
    lv_obj_t *topbar = lv_obj_create(scr);
    lv_obj_remove_style_all(topbar);
    lv_obj_set_size(topbar, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(topbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(topbar, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_border_width(topbar, 0, 0);
    lv_obj_set_style_border_side(topbar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(topbar, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(topbar, 2, 0);
    lv_obj_set_style_pad_bottom(topbar, 8, 0);
    lv_obj_set_style_pad_bottom(topbar, 8, 0);

    s_title_label = lv_label_create(topbar);
    lv_label_set_text(s_title_label, "MISSION CONTROL");
    lv_obj_set_style_text_color(s_title_label, COLOR_CYAN, 0);
    lv_obj_set_style_text_font(s_title_label, &lv_font_montserrat_24, 0);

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
    s_widgets_row = lv_obj_create(scr);
    lv_obj_remove_style_all(s_widgets_row);
    lv_obj_set_size(s_widgets_row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_widgets_row, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_top(s_widgets_row, 8, 0);
    lv_obj_set_style_pad_gap(s_widgets_row, 10, 0);
    lv_obj_add_flag(s_widgets_row, LV_OBJ_FLAG_HIDDEN);

    // Grille des tuiles épinglées, même esprit que .master-tile.
    s_grid = lv_obj_create(scr);
    lv_obj_remove_style_all(s_grid);
    lv_obj_set_size(s_grid, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_grow(s_grid, 1);
    lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_top(s_grid, 10, 0);
    lv_obj_set_style_pad_gap(s_grid, 10, 0);

    // Pied de page : compteurs globaux + horodatage du dernier rafraîchissement.
    s_footer_label = lv_label_create(scr);
    lv_label_set_text(s_footer_label, "");
    lv_obj_set_style_text_color(s_footer_label, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(s_footer_label, &lv_font_montserrat_14, 0);

    s_error_banner = lv_label_create(scr);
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
    lv_obj_set_style_radius(card, 6, 0);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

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

// Icône météo dessinée à la main (cercle soleil + rectangle nuage + traits
// de pluie) — pas d'image/police d'icônes embarquée, cohérent avec le
// reste du firmware (pas de dépendance ajoutée pour ça).
static void draw_weather_icon(lv_obj_t *parent, const char *icon)
{
    bool has_sun = (strcmp(icon, "sun") == 0 || strcmp(icon, "sun-cloud") == 0);
    bool has_cloud = (strcmp(icon, "sun-cloud") == 0 || strcmp(icon, "cloud") == 0 ||
                       strcmp(icon, "rain-light") == 0 || strcmp(icon, "rain-heavy") == 0);
    bool has_rain = (strcmp(icon, "rain-light") == 0 || strcmp(icon, "rain-heavy") == 0);
    int rain_lines = strcmp(icon, "rain-heavy") == 0 ? 3 : 1;

    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 44, 44);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    if (has_sun) {
        lv_obj_t *sun = lv_obj_create(box);
        lv_obj_remove_style_all(sun);
        lv_obj_set_size(sun, has_cloud ? 20 : 30, has_cloud ? 20 : 30);
        lv_obj_set_style_radius(sun, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(sun, COLOR_SUN, 0);
        lv_obj_set_style_bg_opa(sun, LV_OPA_COVER, 0);
        lv_obj_align(sun, has_cloud ? LV_ALIGN_TOP_RIGHT : LV_ALIGN_CENTER, 0, 0);
    }
    if (has_cloud) {
        lv_obj_t *cloud = lv_obj_create(box);
        lv_obj_remove_style_all(cloud);
        lv_obj_set_size(cloud, 36, 20);
        lv_obj_set_style_radius(cloud, 10, 0);
        lv_obj_set_style_bg_color(cloud, COLOR_CLOUD, 0);
        lv_obj_set_style_bg_opa(cloud, LV_OPA_COVER, 0);
        lv_obj_align(cloud, has_rain ? LV_ALIGN_TOP_LEFT : LV_ALIGN_BOTTOM_LEFT, 0, has_rain ? 2 : 0);
    }
    if (has_rain) {
        for (int i = 0; i < rain_lines; i++) {
            lv_obj_t *drop = lv_obj_create(box);
            lv_obj_remove_style_all(drop);
            lv_obj_set_size(drop, 2, 10);
            lv_obj_set_style_bg_color(drop, COLOR_RAIN, 0);
            lv_obj_set_style_bg_opa(drop, LV_OPA_COVER, 0);
            lv_obj_align(drop, LV_ALIGN_BOTTOM_LEFT, 6 + i * 10, 0);
        }
    }
}

static void make_weather_widget(lv_obj_t *parent, const mc_summary_t *summary)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 180, 60);
    lv_obj_set_style_bg_color(card, COLOR_PANEL, 0);
    lv_obj_set_style_border_color(card, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 6, 0);
    lv_obj_set_style_pad_all(card, 8, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(card, 10, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    draw_weather_icon(card, summary->widget_weather_icon);

    lv_obj_t *text_col = lv_obj_create(card);
    lv_obj_remove_style_all(text_col);
    lv_obj_set_size(text_col, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(text_col, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(text_col, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *temp = lv_label_create(text_col);
    char temp_text[16];
    snprintf(temp_text, sizeof(temp_text), "%d°C", summary->widget_weather_temp);
    lv_label_set_text(temp, temp_text);
    lv_obj_set_style_text_color(temp, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(temp, &lv_font_montserrat_24, 0);

    if (summary->widget_weather_city[0]) {
        lv_obj_t *city = lv_label_create(text_col);
        lv_label_set_text(city, summary->widget_weather_city);
        lv_obj_set_style_text_color(city, COLOR_CYAN, 0);
        lv_obj_set_style_text_font(city, &lv_font_montserrat_14, 0);
    }
}

void mc_ui_update(const mc_summary_t *summary)
{
    lv_obj_add_flag(s_error_banner, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_status_label, "connecté");

    lv_obj_clean(s_widgets_row);
    if (summary->widget_weather_present) {
        make_weather_widget(s_widgets_row, summary);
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
        lv_label_set_text(empty, "Aucune tuile épinglée — épingle un projet dans Mission Control.");
            lv_obj_set_style_text_color(empty, COLOR_TEXT, 0);
        }
    }

    char footer[200];
    snprintf(footer, sizeof(footer),
             "%d projets · ACTIF %d · RALENTI %d · DORMANT %d · GitHub Radar %d suivis · %s · v%s",
             summary->project_count, summary->status_actif, summary->status_ralenti,
             summary->status_dormant, summary->github_radar_watching, summary->generated_at,
             esp_app_get_description()->version);
    lv_label_set_text(s_footer_label, footer);
}

void mc_ui_show_error(const char *message)
{
    lv_label_set_text(s_status_label, "déconnecté");
    lv_label_set_text(s_error_banner, message);
    lv_obj_clear_flag(s_error_banner, LV_OBJ_FLAG_HIDDEN);
}

void mc_ui_show_notice(const char *message)
{
    lv_label_set_text(s_status_label, message);
}
