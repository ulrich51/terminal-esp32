#include <time.h>
#include "app_clock.h"
#include "app_shell.h"
#include "app_time.h"
#include "svc_rtc.h"
#include "ui_theme.h"

static lv_obj_t *s_time;
static lv_obj_t *s_date;
static lv_obj_t *s_seconds;

static void tick(lv_timer_t *timer)
{
    static const char *days[] = { "dimanche", "lundi", "mardi", "mercredi", "jeudi", "vendredi", "samedi" };
    static const char *months[] = { "janvier", "fevrier", "mars", "avril", "mai", "juin", "juillet",
                                    "aout", "septembre", "octobre", "novembre", "decembre" };
    if (!svc_rtc_time_valid()) {
        lv_label_set_text(s_time, "--:--:--");
        lv_label_set_text(s_date, "Heure non reglee : connecter le Wi-Fi");
        return;
    }
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    lv_label_set_text_fmt(s_time, "%02d:%02d:%02d", t.tm_hour, t.tm_min, t.tm_sec);
    lv_label_set_text_fmt(s_date, "%s %d %s %d", days[t.tm_wday], t.tm_mday, months[t.tm_mon], t.tm_year + 1900);
    lv_bar_set_value(s_seconds, t.tm_sec, LV_ANIM_OFF);
}

void app_clock_open(void)
{
    lv_obj_t *page = shell_open("Horloge");
    if (!page) return;
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(page, 24, 0);

    s_time = ui_label(page, "", COLOR_CYAN, &lv_font_montserrat_48);
    lv_obj_set_style_text_align(s_time, LV_TEXT_ALIGN_CENTER, 0);
    s_seconds = lv_bar_create(page);
    lv_obj_set_size(s_seconds, LV_PCT(70), 6);
    lv_bar_set_range(s_seconds, 0, 59);
    s_date = ui_label(page, "", COLOR_TEXT, &lv_font_montserrat_20);
    lv_obj_set_style_text_align(s_date, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *source = ui_label(page, "RTC - Europe/Paris", COLOR_DORMANT, &lv_font_montserrat_14);
    lv_obj_set_style_text_align(source, LV_TEXT_ALIGN_CENTER, 0);

    ui_button(page, LV_SYMBOL_EDIT " Regler la date et l'heure", app_time_open_event, NULL);

    shell_page_timer(page, tick, 250);
}
