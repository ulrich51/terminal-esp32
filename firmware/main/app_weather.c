#include <stdio.h>
#include <string.h>
#include <time.h>
#include "app_shell.h"
#include "app_weather.h"
#include "svc_rtc.h"
#include "ui_assets.h"
#include "ui_theme.h"

// Mêmes clés et libellés que WEATHER_META (web/app.js).
static const struct {
    const char *key;
    const char *label;
    const lv_image_dsc_t *small, *medium, *large;
} KINDS[] = {
    { "sun", "Ensoleille", &img_wx_sun_24, &img_wx_sun_40, &img_wx_sun_96 },
    { "sun-cloud", "Eclaircies", &img_wx_sun_cloud_24, &img_wx_sun_cloud_40, &img_wx_sun_cloud_96 },
    { "cloud", "Nuageux", &img_wx_cloud_24, &img_wx_cloud_40, &img_wx_cloud_96 },
    { "rain-light", "Pluie legere", &img_wx_rain_light_24, &img_wx_rain_light_40, &img_wx_rain_light_96 },
    { "rain-heavy", "Pluie forte", &img_wx_rain_heavy_24, &img_wx_rain_heavy_40, &img_wx_rain_heavy_96 },
};

static mc_weather_t s_weather;
static bool s_received;
static unsigned s_generation;
static lv_obj_t *s_body;
static unsigned s_shown_generation;
static char s_shown_hour[14];

static int kind(const char *key)
{
    for (int i = 0; i < (int)(sizeof(KINDS) / sizeof(KINDS[0])); i++) {
        if (strcmp(KINDS[i].key, key) == 0) return i;
    }
    return 2; // nuageux
}

const lv_image_dsc_t *app_weather_icon(const char *key, int size)
{
    int i = kind(key);
    return size <= 24 ? KINDS[i].small : size <= 40 ? KINDS[i].medium : KINDS[i].large;
}

static void format_temp(char *text, size_t size, bool known, int temp)
{
    if (known) {
        snprintf(text, size, "%d°", temp);
    } else {
        snprintf(text, size, "--");
    }
}

void app_weather_update(const mc_weather_t *weather)
{
    s_weather = *weather;
    s_received = true;
    s_generation++;
    char temp[16];
    format_temp(temp, sizeof(temp), weather->has_temp, weather->temp);
    shell_set_weather(app_weather_icon(weather->icon, 24), temp);
}

static void current_hour(char *hour, size_t size)
{
    hour[0] = '\0';
    if (!svc_rtc_time_valid()) return;
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    strftime(hour, size, "%Y-%m-%dT%H", &t);
}

// Première entrée à afficher : celle de l'heure courante. Si des données
// fraîches semblent toutes « passées », le lieu est dans un autre fuseau :
// on garde alors la liste du serveur, qui commence déjà à son heure courante.
static int first_hour(const char *now)
{
    if (!now[0]) return 0;
    int i = 0;
    while (i < s_weather.hour_count && strcmp(s_weather.hours[i].hour, now) < 0) i++;
    return (!s_weather.stale && i > 2) ? 0 : i;
}

static lv_obj_t *box(lv_obj_t *parent, lv_flex_flow_t flow)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_flex_align(o, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *value, lv_color_t color, const lv_font_t *font)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, value);
    lv_obj_set_style_text_color(label, color, 0);
    lv_obj_set_style_text_font(label, font, 0);
    return label;
}

static void hour_card(lv_obj_t *parent, const mc_hour_t *hour)
{
    lv_obj_t *card = box(parent, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(card, 76, 168);
    lv_obj_set_style_bg_color(card, COLOR_PANEL, 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, COLOR_BORDER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_pad_ver(card, 12, 0);
    lv_obj_set_style_pad_gap(card, 12, 0);

    char line[24];
    snprintf(line, sizeof(line), "%.2s h", strlen(hour->hour) >= 13 ? hour->hour + 11 : "--");
    text(card, line, COLOR_CYAN, &lv_font_montserrat_16);
    lv_obj_t *icon = lv_image_create(card);
    lv_image_set_src(icon, app_weather_icon(hour->icon, 40));
    format_temp(line, sizeof(line), hour->has_temp, hour->temp);
    text(card, line, COLOR_TEXT, &lv_font_montserrat_20);
    if (hour->precipitation > 0) {
        lv_obj_t *rain = box(card, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_gap(rain, 2, 0);
        lv_obj_t *drop = lv_image_create(rain);
        lv_image_set_src(drop, &img_drop);
        snprintf(line, sizeof(line), "%d%%", hour->precipitation);
        text(rain, line, COLOR_TEXT, &lv_font_montserrat_14);
    }
}

static void render(const char *now)
{
    lv_obj_clean(s_body);
    if (!s_received) {
        text(s_body, "Chargement de la meteo...", COLOR_TEXT, &lv_font_montserrat_16);
        return;
    }
    char line[120], place[104];
    snprintf(line, sizeof(line), "%s%s%s", s_weather.city,
             s_weather.country[0] ? ", " : "", s_weather.country);
    ui_ascii(place, sizeof(place), line);
    text(s_body, place, COLOR_CYAN, &lv_font_montserrat_20);

    lv_obj_t *current = box(s_body, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(current, 20, 0);
    lv_obj_t *icon = lv_image_create(current);
    lv_image_set_src(icon, app_weather_icon(s_weather.icon, 96));
    lv_obj_t *details = box(current, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(details, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    if (s_weather.has_temp) {
        snprintf(line, sizeof(line), "%d°C", s_weather.temp);
    } else {
        snprintf(line, sizeof(line), "--");
    }
    text(details, line, COLOR_TEXT, &lv_font_montserrat_48);
    text(details, KINDS[kind(s_weather.icon)].label, COLOR_TEXT, &lv_font_montserrat_20);
    if (s_weather.stale) text(details, "non actualise", COLOR_RALENTI, &lv_font_montserrat_14);

    lv_obj_t *strip = box(s_body, LV_FLEX_FLOW_ROW);
    lv_obj_set_size(strip, LV_PCT(100), 172);
    lv_obj_set_style_pad_gap(strip, 8, 0);
    lv_obj_add_flag(strip, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(strip, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(strip, LV_SCROLLBAR_MODE_OFF);
    for (int i = first_hour(now); i < s_weather.hour_count; i++) {
        hour_card(strip, &s_weather.hours[i]);
    }
}

// Ne redessine que sur nouvelles données ou changement d'heure, pour ne pas
// remettre le défilement à zéro.
static void tick(lv_timer_t *timer)
{
    char now[14];
    current_hour(now, sizeof(now));
    if (s_shown_generation == s_generation && strcmp(now, s_shown_hour) == 0) return;
    s_shown_generation = s_generation;
    strlcpy(s_shown_hour, now, sizeof(s_shown_hour));
    render(now);
}

void app_weather_open(void)
{
    lv_obj_t *page = shell_open("Meteo");
    if (!page) return;
    s_body = box(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_width(s_body, LV_PCT(100));
    lv_obj_set_style_pad_gap(s_body, 18, 0);
    s_shown_generation = s_generation - 1; // force le premier rendu
    shell_page_timer(page, tick, 1000);
}
