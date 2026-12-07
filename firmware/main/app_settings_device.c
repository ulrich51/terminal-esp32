// Réglages Audio, Affichage, Alimentation et À propos.
#include <stdio.h>
#include "app_settings_pages.h"
#include "app_shell.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_mac.h"
#include "esp_psram.h"
#include "svc_audio.h"
#include "svc_i2c.h"
#include "svc_power.h"
#include "svc_settings.h"
#include "svc_sleep.h"
#include "ui_theme.h"

static lv_obj_t *s_value;
static lv_obj_t *s_audio_status;
static lv_obj_t *s_music_label;
static lv_obj_t *s_power_info;

// ---- Audio ---------------------------------------------------------------

static void volume_changed(lv_event_t *e)
{
    int volume = (int)lv_slider_get_value(lv_event_get_target_obj(e)) * 5;
    lv_label_set_text_fmt(s_value, "Volume : %d %%", volume);
    svc_audio_set_volume(volume); // audible pendant la musique de test
}

static void volume_released(lv_event_t *e)
{
    settings_set_volume(lv_slider_get_value(lv_event_get_target_obj(e)) * 5);
}

static void mic_test_clicked(lv_event_t *e)
{
    svc_audio_mic_test();
}

static void music_clicked(lv_event_t *e)
{
    svc_audio_music_toggle();
}

static void audio_closed(lv_event_t *e)
{
    svc_audio_stop();
}

static void audio_tick(lv_timer_t *timer)
{
    audio_state_t state = svc_audio_state();
    lv_label_set_text(s_music_label, state == AUDIO_MUSIC ? LV_SYMBOL_STOP " Arreter la musique"
                                                          : LV_SYMBOL_PLAY " Musique de test");
    switch (state) {
    case AUDIO_RECORDING:
        lv_label_set_text(s_audio_status, "Enregistrement : parlez maintenant...");
        break;
    case AUDIO_PLAYING:
        lv_label_set_text_fmt(s_audio_status, "Reecoute de votre voix (amplifiee x%d.%d)...",
                              svc_audio_playback_gain_x10() / 10, svc_audio_playback_gain_x10() % 10);
        break;
    case AUDIO_MUSIC:
        lv_label_set_text(s_audio_status, "Musique en cours : reglez le volume.");
        break;
    case AUDIO_ERROR:
        lv_label_set_text(s_audio_status, "Echec du test audio (voir journal serie).");
        break;
    default:
        lv_label_set_text_fmt(s_audio_status, "Pret - crete du dernier enregistrement : %d %%",
                              svc_audio_last_peak());
        break;
    }
}

void settings_audio_open(lv_event_t *e)
{
    lv_obj_t *page = shell_open("Audio");
    if (!page) return;
    lv_obj_add_event_cb(page, audio_closed, LV_EVENT_DELETE, NULL);
    s_value = ui_label(page, "", COLOR_TEXT, &lv_font_montserrat_20);
    lv_label_set_text_fmt(s_value, "Volume : %d %%", settings_volume());
    lv_obj_t *slider = ui_slider(page, 0, 20, settings_volume() / 5);
    lv_obj_add_event_cb(slider, volume_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(slider, volume_released, LV_EVENT_RELEASED, NULL);
    ui_label(page, "Regle la lecture et le gain des micros.", COLOR_DORMANT, &lv_font_montserrat_14);
    lv_obj_t *music = ui_button(page, LV_SYMBOL_PLAY " Musique de test", music_clicked, NULL);
    s_music_label = lv_obj_get_child(music, 0);
    ui_button(page, LV_SYMBOL_AUDIO " Test micro (4 s puis reecoute)", mic_test_clicked, NULL);
    s_audio_status = ui_label(page, "", COLOR_CYAN, &lv_font_montserrat_16);
    ui_label(page, "Annulation d'echo : non disponible dans cette version.",
             COLOR_DORMANT, &lv_font_montserrat_14);
    shell_page_timer(page, audio_tick, 300);
}

// ---- Affichage -----------------------------------------------------------

static void brightness_changed(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target_obj(e));
    bsp_display_brightness_set(v);
    lv_label_set_text_fmt(s_value, "Luminosite : %d %%", v);
}

static void brightness_released(lv_event_t *e)
{
    settings_set_brightness(lv_slider_get_value(lv_event_get_target_obj(e)));
}

void settings_display_open(lv_event_t *e)
{
    lv_obj_t *page = shell_open("Affichage");
    if (!page) return;
    s_value = ui_label(page, "", COLOR_TEXT, &lv_font_montserrat_20);
    lv_label_set_text_fmt(s_value, "Luminosite : %d %%", settings_brightness());
    lv_obj_t *slider = ui_slider(page, 10, 100, settings_brightness());
    lv_obj_add_event_cb(slider, brightness_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(slider, brightness_released, LV_EVENT_RELEASED, NULL);
}

// ---- Alimentation --------------------------------------------------------

static void power_tick(lv_timer_t *timer)
{
    power_status_t p;
    svc_power_read(&p);
    char battery[96], temp[32] = "indisponible";
    if (p.cpu_temp_ok) snprintf(temp, sizeof(temp), "%.1f °C", p.cpu_temp_c);

    if (!p.pmic_ok) {
        snprintf(battery, sizeof(battery), "PMIC AXP2101 injoignable");
    } else if (!p.battery_present) {
        snprintf(battery, sizeof(battery), "Batterie : absente");
    } else {
        char percent[8] = "?";
        if (p.battery_percent >= 0) snprintf(percent, sizeof(percent), "%d %%", p.battery_percent);
        snprintf(battery, sizeof(battery), "Batterie : %s\nTension : %d.%02d V", percent,
                 p.battery_mv / 1000, p.battery_mv % 1000 / 10);
    }
    const char *charge = p.charge == POWER_CHARGING ? "en charge" :
                         p.charge == POWER_DISCHARGING ? "sur batterie" : "au repos";
    lv_label_set_text_fmt(s_power_info, "%s\nEtat : %s\nUSB : %s\nTemperature CPU : %s", battery,
                          p.pmic_ok ? charge : "?", p.usb_present ? "branche" : "debranche", temp);
}

void settings_power_open(lv_event_t *e)
{
    lv_obj_t *page = shell_open("Alimentation");
    if (!page) return;
    s_power_info = ui_label(page, "", COLOR_TEXT, &lv_font_montserrat_20);
    lv_obj_set_style_text_line_space(s_power_info, 12, 0);
    shell_page_timer(page, power_tick, 1000);
}

// ---- À propos ------------------------------------------------------------

void settings_about_open(lv_event_t *e)
{
    lv_obj_t *page = shell_open("A propos");
    if (!page) return;
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);

    ui_label(page, "Firmware Nico", COLOR_CYAN, &lv_font_montserrat_24);

    char text[512];
    snprintf(text, sizeof(text),
             "Version : %s\nESP-IDF : %s\nLVGL : %d.%d.%d\nMAC : %02X:%02X:%02X:%02X:%02X:%02X\n"
             "Flash : %u Mo\nPSRAM : %u Mo (%u Ko libres)\nRAM interne libre : %u Ko\n"
             "Ecran : 4\" IPS 480 x 480, ST7701 RGB\nTactile : GT911",
             esp_app_get_description()->version, esp_get_idf_version(),
             lv_version_major(), lv_version_minor(), lv_version_patch(),
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
             (unsigned)(flash >> 20), (unsigned)(esp_psram_get_size() >> 20),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 10),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10));
    lv_obj_t *label = ui_label(page, text, COLOR_TEXT, &lv_font_montserrat_16);
    lv_obj_set_style_text_line_space(label, 8, 0);

    char chips[192];
    size_t used = snprintf(chips, sizeof(chips), "Puces I2C :");
    for (int i = 0; i < SVC_I2C_CHIPS && used < sizeof(chips); i++) {
        used += snprintf(chips + used, sizeof(chips) - used, "\n%s : %s", svc_i2c_chips[i].name,
                         svc_i2c_present(svc_i2c_chips[i].address) ? "detectee" : "absente");
    }
    ui_label(page, chips, COLOR_DORMANT, &lv_font_montserrat_14);
}

// ---- Veille --------------------------------------------------------------

void settings_sleep_open(lv_event_t *e)
{
    svc_sleep_now();
}
