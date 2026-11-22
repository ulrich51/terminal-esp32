#include <stdio.h>
#include <string.h>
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

static lv_obj_t *s_title_label;
static lv_obj_t *s_status_label;
static lv_obj_t *s_grid;
static lv_obj_t *s_footer_label;
static lv_obj_t *s_error_banner;

static lv_color_t status_color(const char *status)
{
    if (strcmp(status, "ACTIF") == 0) return COLOR_ACTIF;
    if (strcmp(status, "RALENTI") == 0) return COLOR_RALENTI;
    return COLOR_DORMANT;
}

void mc_ui_build(void)
{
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

static lv_obj_t *make_tile(lv_obj_t *parent, const mc_pinned_tile_t *tile)
{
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

    return card;
}

void mc_ui_update(const mc_summary_t *summary)
{
    lv_obj_add_flag(s_error_banner, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_status_label, "connecté");

    lv_obj_clean(s_grid);
    for (int i = 0; i < summary->pinned_count; i++) {
        make_tile(s_grid, &summary->pinned[i]);
    }
    if (summary->pinned_count == 0) {
        lv_obj_t *empty = lv_label_create(s_grid);
        lv_label_set_text(empty, "Aucune tuile épinglée — épingle un projet dans Mission Control.");
        lv_obj_set_style_text_color(empty, COLOR_TEXT, 0);
    }

    char footer[160];
    snprintf(footer, sizeof(footer),
             "%d projets · ACTIF %d · RALENTI %d · DORMANT %d · GitHub Radar %d suivis · %s",
             summary->project_count, summary->status_actif, summary->status_ralenti,
             summary->status_dormant, summary->github_radar_watching, summary->generated_at);
    lv_label_set_text(s_footer_label, footer);
}

void mc_ui_show_error(const char *message)
{
    lv_label_set_text(s_status_label, "déconnecté");
    lv_label_set_text(s_error_banner, message);
    lv_obj_clear_flag(s_error_banner, LV_OBJ_FLAG_HIDDEN);
}
