#pragma once

#include "lvgl.h"

// Palette reprise de web/style.css (:root) de Mission Control.
// Les polices Montserrat intégrées à LVGL ne couvrent que l'ASCII, « ° »
// et « • » : les libellés de l'interface sont écrits sans accents.
#define COLOR_BG lv_color_hex(0x05070a)
#define COLOR_PANEL lv_color_hex(0x0b0f16)
#define COLOR_BORDER lv_color_hex(0x2c3a4a)
#define COLOR_CYAN lv_color_hex(0x22d3ee)
#define COLOR_TEXT lv_color_hex(0xd2d6e0)
#define COLOR_ACTIF lv_color_hex(0x4ade80)
#define COLOR_RALENTI lv_color_hex(0xfacc15)
#define COLOR_DORMANT lv_color_hex(0x64748b)
#define COLOR_ERROR lv_color_hex(0xef4444)

// Texte sur toute la largeur du parent, avec retour à la ligne.
lv_obj_t *ui_label(lv_obj_t *parent, const char *text, lv_color_t color, const lv_font_t *font);
lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user_data);
// Les deux équerres cyan des tuiles de Mission Control (haut gauche et bas
// droite). offset est compté depuis la zone de contenu de la carte.
void ui_brackets(lv_obj_t *card, int size, int offset);
// Copie src (UTF-8) sans accents : les polices intégrées ne les ont pas.
void ui_ascii(char *dst, size_t size, const char *src);
lv_obj_t *ui_slider(lv_obj_t *parent, int min, int max, int value);
