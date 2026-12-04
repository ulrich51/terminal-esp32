#include "ui_theme.h"

lv_obj_t *ui_label(lv_obj_t *parent, const char *text, lv_color_t color, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(label, LV_PCT(100));
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
}

lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *user_data)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_height(button, 48);
    lv_obj_set_style_bg_color(button, COLOR_PANEL, 0);
    lv_obj_set_style_border_color(button, COLOR_CYAN, 0);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_add_event_cb(button, cb, LV_EVENT_CLICKED, user_data);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, COLOR_CYAN, 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_16, 0);
    lv_obj_center(label);
    return button;
}

lv_obj_t *ui_slider(lv_obj_t *parent, int min, int max, int value)
{
    lv_obj_t *slider = lv_slider_create(parent);
    lv_obj_set_size(slider, LV_PCT(90), 18);
    lv_obj_set_style_margin_all(slider, 18, 0);
    lv_obj_set_ext_click_area(slider, 16);
    lv_slider_set_range(slider, min, max);
    lv_slider_set_value(slider, value, LV_ANIM_OFF);
    return slider;
}

void ui_brackets(lv_obj_t *card, int size, int offset)
{
    for (int i = 0; i < 2; i++) {
        lv_obj_t *corner = lv_obj_create(card);
        lv_obj_remove_style_all(corner);
        lv_obj_add_flag(corner, LV_OBJ_FLAG_IGNORE_LAYOUT);
        lv_obj_remove_flag(corner, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(corner, size, size);
        lv_obj_set_style_border_color(corner, COLOR_CYAN, 0);
        lv_obj_set_style_border_width(corner, 2, 0);
        lv_obj_set_style_border_opa(corner, LV_OPA_40, 0);
        lv_obj_set_style_border_side(corner, i ? LV_BORDER_SIDE_BOTTOM | LV_BORDER_SIDE_RIGHT
                                               : LV_BORDER_SIDE_TOP | LV_BORDER_SIDE_LEFT, 0);
        if (i) {
            lv_obj_align(corner, LV_ALIGN_BOTTOM_RIGHT, -offset, -offset);
        } else {
            lv_obj_align(corner, LV_ALIGN_TOP_LEFT, offset, offset);
        }
    }
}

void ui_ascii(char *dst, size_t size, const char *src)
{
    // Lettres latines U+00C0..U+00FF (octet 0xC3 suivi de 0x80..0xBF).
    static const char latin[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    size_t n = 0;
    while (*src && n + 1 < size) {
        unsigned char c = *src++;
        if (c < 0x80) {
            dst[n++] = c;
            continue;
        }
        unsigned char next = *src;
        if (c == 0xC3 && next >= 0x80 && next <= 0xBF) {
            dst[n++] = latin[next - 0x80];
        } else {
            dst[n++] = '?';
        }
        while ((*src & 0xC0) == 0x80) src++;
    }
    dst[n] = '\0';
}
