#include <time.h>
#include "app_shell.h"
#include "svc_power.h"
#include "svc_rtc.h"
#include "svc_wifi.h"
#include "ui_assets.h"
#include "ui_theme.h"

#define BAR_HEIGHT 48
#define CONTENT_HEIGHT (480 - BAR_HEIGHT)
#define TILE_W 222
#define TILE_H 186
#define TILES_PER_PAGE 4
#define STACK_MAX 6

typedef struct {
    lv_obj_t *page;
    const char *title;
    bool persistent;
} entry_t;

static lv_obj_t *s_content;
static lv_obj_t *s_back;
static lv_obj_t *s_title;
static lv_obj_t *s_status;
static lv_obj_t *s_clock;
static lv_obj_t *s_weather_zone;
static lv_obj_t *s_weather_icon;
static lv_obj_t *s_weather_text;
static lv_obj_t *s_settings_zone;
static lv_obj_t *s_network_zone;
static lv_obj_t *s_clock_zone;
static entry_t s_stack[STACK_MAX];
static int s_depth; // la profondeur 0 correspond à l'accueil
static char s_titles[STACK_MAX][33];

static void refresh_bar(void)
{
    if (s_depth > 1) {
        lv_obj_remove_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_back, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text(s_title, s_stack[s_depth - 1].title);
}

static void push(lv_obj_t *page, const char *title, bool persistent)
{
    if (s_depth) lv_obj_add_flag(s_stack[s_depth - 1].page, LV_OBJ_FLAG_HIDDEN);
    lv_snprintf(s_titles[s_depth], sizeof(s_titles[0]), "%s", title);
    s_stack[s_depth] = (entry_t){ .page = page, .title = s_titles[s_depth], .persistent = persistent };
    s_depth++;
    lv_obj_remove_flag(page, LV_OBJ_FLAG_HIDDEN);
    refresh_bar();
}

static void back_clicked(lv_event_t *e)
{
    if (s_depth <= 1) return;
    entry_t top = s_stack[--s_depth];
    lv_obj_add_flag(top.page, LV_OBJ_FLAG_HIDDEN);
    if (!top.persistent) lv_obj_delete_async(top.page);
    lv_obj_remove_flag(s_stack[s_depth - 1].page, LV_OBJ_FLAG_HIDDEN);
    refresh_bar();
}

void shell_go_home(void)
{
    // Appelé depuis l'en-tête, hors des pages : suppression immédiate possible.
    while (s_depth > 1) {
        entry_t top = s_stack[--s_depth];
        lv_obj_add_flag(top.page, LV_OBJ_FLAG_HIDDEN);
        if (!top.persistent) lv_obj_delete(top.page);
    }
    lv_obj_remove_flag(s_stack[0].page, LV_OBJ_FLAG_HIDDEN);
    refresh_bar();
}

static lv_obj_t *new_page(void)
{
    lv_obj_t *page = lv_obj_create(s_content);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(page, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    return page;
}

lv_obj_t *shell_open(const char *title)
{
    if (s_depth >= STACK_MAX) return NULL;
    lv_obj_t *page = new_page();
    lv_obj_set_style_pad_all(page, 14, 0);
    lv_obj_set_style_pad_gap(page, 10, 0);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    push(page, title, false);
    return page;
}

void shell_show(lv_obj_t *page, const char *title)
{
    if (s_depth >= STACK_MAX || s_stack[s_depth - 1].page == page) return;
    push(page, title, true);
}

lv_obj_t *shell_content(void)
{
    return s_content;
}

static void timer_cleanup(lv_event_t *e)
{
    lv_timer_delete(lv_event_get_user_data(e));
}

void shell_page_timer(lv_obj_t *page, lv_timer_cb_t cb, uint32_t period_ms)
{
    lv_timer_t *timer = lv_timer_create(cb, period_ms, page);
    lv_obj_add_event_cb(page, timer_cleanup, LV_EVENT_DELETE, timer);
    cb(timer);
}

static void page_changed(lv_event_t *e)
{
    lv_obj_t *view = lv_event_get_target_obj(e);
    lv_obj_t *dots = lv_event_get_user_data(e);
    int active = lv_obj_get_index(lv_tileview_get_tile_active(view));
    for (int i = 0; i < (int)lv_obj_get_child_count(dots); i++) {
        lv_obj_set_style_bg_color(lv_obj_get_child(dots, i), i == active ? COLOR_CYAN : COLOR_BORDER, 0);
    }
}

static void rotate_ring(void *ring, int32_t angle)
{
    lv_image_set_rotation(ring, angle);
}

static void breathe(void *glyph, int32_t opa)
{
    lv_obj_set_style_opa(glyph, opa, 0);
}

static void spin(lv_obj_t *parent, const lv_image_dsc_t *src, uint32_t period_ms, bool reverse)
{
    lv_obj_t *ring = lv_image_create(parent);
    lv_image_set_src(ring, src);
    lv_obj_center(ring);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, ring);
    lv_anim_set_exec_cb(&a, rotate_ring);
    lv_anim_set_values(&a, reverse ? 3600 : 0, reverse ? 0 : 3600); // dixièmes de degré
    lv_anim_set_duration(&a, period_ms);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

// Icône animée de .master-tile : deux anneaux pointillés en rotation inverse,
// un cercle fin et un glyphe (ou logo) qui pulse au centre.
static void make_hud_icon(lv_obj_t *card, const shell_tile_t *tile)
{
    lv_obj_t *hud = lv_obj_create(card);
    lv_obj_remove_style_all(hud);
    lv_obj_set_size(hud, 96, 96);
    lv_obj_remove_flag(hud, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

    spin(hud, &img_ring_outer, 16000, false);
    spin(hud, &img_ring_tick, 22000, true);

    lv_obj_t *inner = lv_obj_create(hud);
    lv_obj_remove_style_all(inner);
    lv_obj_set_size(inner, 68, 68);
    lv_obj_center(inner);
    lv_obj_set_style_radius(inner, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(inner, 1, 0);
    lv_obj_set_style_border_color(inner, COLOR_CYAN, 0);
    lv_obj_set_style_border_opa(inner, LV_OPA_30, 0);
    lv_obj_remove_flag(inner, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *glyph;
    if (tile->image) {
        glyph = lv_image_create(hud);
        lv_image_set_src(glyph, tile->image);
    } else {
        glyph = lv_label_create(hud);
        lv_label_set_text(glyph, tile->icon);
        lv_obj_set_style_text_color(glyph, COLOR_CYAN, 0);
        lv_obj_set_style_text_font(glyph, &lv_font_montserrat_32, 0);
    }
    lv_obj_center(glyph);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, glyph);
    lv_anim_set_exec_cb(&a, breathe);
    lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_60);
    lv_anim_set_duration(&a, 1800);
    lv_anim_set_reverse_duration(&a, 1800);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

static void make_tile(lv_obj_t *parent, const shell_tile_t *tile)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, TILE_W, TILE_H);
    lv_obj_set_style_bg_color(card, COLOR_PANEL, 0);
    lv_obj_set_style_bg_color(card, COLOR_BORDER, LV_STATE_PRESSED);
    lv_obj_set_style_border_color(card, COLOR_BORDER, 0);
    lv_obj_set_style_border_color(card, COLOR_CYAN, LV_STATE_PRESSED);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_radius(card, 0, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(card, 18, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    ui_brackets(card, 20, 14);
    make_hud_icon(card, tile);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, tile->title);
    lv_obj_set_style_text_color(title, COLOR_CYAN, 0);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_letter_space(title, 2, 0);

    // SHORT_CLICKED : un balayage entre deux écrans n'ouvre rien.
    lv_obj_add_event_cb(card, tile->open, LV_EVENT_SHORT_CLICKED, NULL);
}

void shell_tiles(lv_obj_t *parent, const shell_tile_t *tiles, int count)
{
    lv_obj_set_style_pad_all(parent, 0, 0);
    lv_obj_set_style_pad_gap(parent, 0, 0);
    lv_obj_remove_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *view = lv_tileview_create(parent);
    lv_obj_set_size(view, LV_PCT(100), CONTENT_HEIGHT - 20);
    lv_obj_set_style_bg_opa(view, LV_OPA_TRANSP, 0);
    lv_obj_set_scrollbar_mode(view, LV_SCROLLBAR_MODE_OFF);

    int pages = (count + TILES_PER_PAGE - 1) / TILES_PER_PAGE;
    for (int p = 0; p < pages; p++) {
        lv_obj_t *page = lv_tileview_add_tile(view, p, 0, LV_DIR_HOR);
        lv_obj_set_style_pad_all(page, 12, 0);
        lv_obj_set_style_pad_gap(page, 12, 0);
        lv_obj_set_flex_flow(page, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLLABLE);
        for (int i = p * TILES_PER_PAGE; i < count && i < (p + 1) * TILES_PER_PAGE; i++) {
            make_tile(page, &tiles[i]);
        }
    }

    if (pages < 2) return;
    lv_obj_t *dots = lv_obj_create(parent);
    lv_obj_remove_style_all(dots);
    lv_obj_set_size(dots, LV_PCT(100), 20);
    lv_obj_set_flex_flow(dots, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(dots, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(dots, 8, 0);
    for (int p = 0; p < pages; p++) {
        lv_obj_t *dot = lv_obj_create(dots);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 8, 8);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(dot, p == 0 ? COLOR_CYAN : COLOR_BORDER, 0);
    }
    lv_obj_add_event_cb(view, page_changed, LV_EVENT_VALUE_CHANGED, dots);
}

static void status_tick(lv_timer_t *timer)
{
    char clock[8] = "--:--";
    if (svc_rtc_time_valid()) {
        time_t now = time(NULL);
        struct tm t;
        localtime_r(&now, &t);
        strftime(clock, sizeof(clock), "%H:%M", &t);
    }
    wifi_info_t wifi;
    svc_wifi_get_info(&wifi);
    power_status_t power;
    svc_power_read(&power);

    char battery[24] = "";
    if (power.battery_percent >= 0) {
        lv_snprintf(battery, sizeof(battery), " %s%s %d%%",
                    power.charge == POWER_CHARGING ? LV_SYMBOL_CHARGE " " : "",
                    LV_SYMBOL_BATTERY_FULL, power.battery_percent);
    } else if (power.usb_present) {
        lv_snprintf(battery, sizeof(battery), " " LV_SYMBOL_USB);
    }
    lv_label_set_text_fmt(s_status, "%s%s", wifi.connected ? LV_SYMBOL_WIFI : LV_SYMBOL_CLOSE,
                          battery);
    lv_label_set_text(s_clock, clock);
}

// Zone tactile de l'en-tête, sur toute la hauteur de la barre.
static lv_obj_t *header_zone(lv_obj_t *bar)
{
    lv_obj_t *zone = lv_obj_create(bar);
    lv_obj_remove_style_all(zone);
    lv_obj_set_size(zone, LV_SIZE_CONTENT, LV_PCT(100));
    lv_obj_set_style_min_width(zone, 48, 0);
    lv_obj_set_style_pad_hor(zone, 4, 0);
    lv_obj_set_style_pad_gap(zone, 4, 0);
    lv_obj_set_style_bg_color(zone, COLOR_BORDER, LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(zone, LV_OPA_COVER, LV_STATE_PRESSED);
    lv_obj_set_flex_flow(zone, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(zone, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(zone, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_ext_click_area(zone, 6);
    return zone;
}

static lv_obj_t *header_label(lv_obj_t *zone, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(zone);
    lv_label_set_text(label, "");
    lv_obj_set_style_text_color(label, COLOR_TEXT, 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
}

void shell_set_header_actions(lv_event_cb_t weather, lv_event_cb_t settings,
                              lv_event_cb_t network, lv_event_cb_t clock)
{
    lv_obj_add_event_cb(s_weather_zone, weather, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_settings_zone, settings, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_network_zone, network, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_clock_zone, clock, LV_EVENT_CLICKED, NULL);
}

void shell_set_weather(const lv_image_dsc_t *icon, const char *text)
{
    lv_image_set_src(s_weather_icon, icon);
    lv_label_set_text(s_weather_text, text);
    lv_obj_remove_flag(s_weather_zone, LV_OBJ_FLAG_HIDDEN);
}

void shell_init(void)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, COLOR_BG, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *bar = lv_obj_create(screen);
    lv_obj_remove_style_all(bar);
    lv_obj_set_size(bar, LV_PCT(100), BAR_HEIGHT);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_width(bar, 2, 0);
    lv_obj_set_style_border_color(bar, COLOR_BORDER, 0);
    lv_obj_set_style_pad_hor(bar, 8, 0);
    lv_obj_set_style_pad_gap(bar, 6, 0);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_back = ui_button(bar, LV_SYMBOL_LEFT, back_clicked, NULL);
    lv_obj_set_size(s_back, 56, 36);
    lv_obj_set_ext_click_area(s_back, 12);

    s_title = lv_label_create(bar);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_flex_grow(s_title, 1);
    lv_obj_set_height(s_title, lv_font_get_line_height(&lv_font_montserrat_20));
    lv_obj_set_style_text_color(s_title, COLOR_CYAN, 0);
    lv_obj_set_style_text_font(s_title, &lv_font_montserrat_20, 0);

    s_weather_zone = header_zone(bar);
    s_weather_icon = lv_image_create(s_weather_zone);
    s_weather_text = header_label(s_weather_zone, &lv_font_montserrat_16);
    lv_obj_add_flag(s_weather_zone, LV_OBJ_FLAG_HIDDEN);
    s_settings_zone = header_zone(bar);
    lv_label_set_text(header_label(s_settings_zone, &lv_font_montserrat_20), LV_SYMBOL_SETTINGS);
    s_network_zone = header_zone(bar);
    s_status = header_label(s_network_zone, &lv_font_montserrat_14);
    s_clock_zone = header_zone(bar);
    s_clock = header_label(s_clock_zone, &lv_font_montserrat_16);

    s_content = lv_obj_create(screen);
    lv_obj_remove_style_all(s_content);
    lv_obj_set_pos(s_content, 0, BAR_HEIGHT);
    lv_obj_set_size(s_content, LV_PCT(100), CONTENT_HEIGHT);

    lv_timer_ready(lv_timer_create(status_tick, 2000, NULL));
}
