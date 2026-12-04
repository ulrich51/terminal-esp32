#include <stdio.h>
#include <string.h>
#include "app_settings_pages.h"
#include "app_shell.h"
#include "svc_prov.h"
#include "svc_wifi.h"
#include "ui_theme.h"

static lv_obj_t *s_info;
static lv_obj_t *s_list;
static bool s_scan_pending;
static wifi_ap_record_t s_selected;
static lv_obj_t *s_password;

static const char *security_name(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN: return "ouvert";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    case WIFI_AUTH_ENTERPRISE: return "entreprise";
    default: return "autre";
    }
}

static void connect_selected(const char *password)
{
    lv_obj_t *page = shell_open("Connexion");
    if (page) {
        ui_label(page, "Reseau enregistre. Redemarrage...", COLOR_TEXT, &lv_font_montserrat_20);
    }
    svc_wifi_save_and_restart((const char *)s_selected.ssid, password);
}

static void password_ready(lv_event_t *e)
{
    const char *password = lv_textarea_get_text(s_password);
    if (strlen(password) < 8) {
        lv_textarea_set_placeholder_text(s_password, "8 caracteres minimum");
        lv_textarea_set_text(s_password, "");
        return;
    }
    connect_selected(password);
}

static void show_toggled(lv_event_t *e)
{
    bool show = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    lv_textarea_set_password_mode(s_password, !show);
}

static void connect_open_clicked(lv_event_t *e)
{
    connect_selected("");
}

static void network_clicked(lv_event_t *e)
{
    uint16_t count;
    const wifi_ap_record_t *aps = svc_wifi_scan_results(&count);
    int index = (int)(intptr_t)lv_event_get_user_data(e);
    if (index >= count || svc_wifi_scan_state() != SCAN_DONE) return;
    s_selected = aps[index];

    lv_obj_t *page = shell_open((const char *)s_selected.ssid);
    if (!page) return;
    if (s_selected.authmode == WIFI_AUTH_ENTERPRISE || s_selected.authmode == WIFI_AUTH_WEP ||
        s_selected.authmode == WIFI_AUTH_WPA_PSK) {
        ui_label(page, "Securite non prise en charge : WEP, WPA (ancien) et entreprise (802.1X).",
                 COLOR_ERROR, &lv_font_montserrat_16);
        return;
    }
    if (s_selected.authmode == WIFI_AUTH_OPEN) {
        ui_label(page, "Reseau ouvert, sans mot de passe.", COLOR_TEXT, &lv_font_montserrat_16);
        ui_button(page, "Se connecter", connect_open_clicked, NULL);
        return;
    }
    lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    s_password = lv_textarea_create(page);
    lv_textarea_set_one_line(s_password, true);
    lv_textarea_set_password_mode(s_password, true);
    lv_textarea_set_max_length(s_password, 64);
    lv_textarea_set_placeholder_text(s_password, "Mot de passe");
    lv_obj_set_width(s_password, LV_PCT(100));

    lv_obj_t *show = lv_checkbox_create(page);
    lv_checkbox_set_text(show, "Afficher");
    lv_obj_set_style_text_color(show, COLOR_TEXT, 0);
    lv_obj_add_event_cb(show, show_toggled, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *spacer = lv_obj_create(page);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_flex_grow(spacer, 1);

    lv_obj_t *keyboard = lv_keyboard_create(page);
    lv_obj_set_size(keyboard, LV_PCT(100), 240);
    lv_keyboard_set_textarea(keyboard, s_password);
    lv_obj_add_event_cb(keyboard, password_ready, LV_EVENT_READY, NULL);
}

static void fill_list(void)
{
    lv_obj_clean(s_list);
    uint16_t count;
    const wifi_ap_record_t *aps = svc_wifi_scan_results(&count);
    if (svc_wifi_scan_state() == SCAN_FAILED || count == 0) {
        ui_label(s_list, "Aucun reseau trouve.", COLOR_TEXT, &lv_font_montserrat_16);
        return;
    }
    for (int i = 0; i < count; i++) {
        if (!aps[i].ssid[0]) continue; // réseaux masqués
        char line[96];
        snprintf(line, sizeof(line), "%s\n%d dBm - canal %u - %s", (const char *)aps[i].ssid,
                 aps[i].rssi, aps[i].primary, security_name(aps[i].authmode));
        lv_obj_t *button = ui_button(s_list, line, network_clicked, (void *)(intptr_t)i);
        lv_obj_set_size(button, LV_PCT(100), LV_SIZE_CONTENT);
    }
}

static void wifi_tick(lv_timer_t *timer)
{
    wifi_info_t info;
    svc_wifi_get_info(&info);
    char mac[18];
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", info.mac[0], info.mac[1],
             info.mac[2], info.mac[3], info.mac[4], info.mac[5]);
    if (info.connected) {
        lv_label_set_text_fmt(s_info, "Connecte : %s\nIP %s - %d dBm\nMAC %s",
                              info.ssid, info.ip, info.rssi, mac);
    } else {
        lv_label_set_text_fmt(s_info, "Non connecte\nMAC %s", mac);
    }
    if (s_scan_pending && svc_wifi_scan_state() != SCAN_RUNNING) {
        s_scan_pending = false;
        fill_list();
    }
}

static void scan_clicked(lv_event_t *e)
{
    lv_obj_clean(s_list);
    ui_label(s_list, "Recherche...", COLOR_TEXT, &lv_font_montserrat_16);
    s_scan_pending = true;
    svc_wifi_scan_start();
}

static void hotspot_closed(lv_event_t *e)
{
    svc_prov_stop();
}

static void hotspot_clicked(lv_event_t *e)
{
    lv_obj_t *page = shell_open("Hotspot");
    if (!page) return;
    prov_ap_t ap;
    if (svc_prov_start(&ap) != ESP_OK) {
        ui_label(page, "Impossible de demarrer le hotspot.", COLOR_ERROR, &lv_font_montserrat_16);
        return;
    }
    lv_obj_add_event_cb(page, hotspot_closed, LV_EVENT_DELETE, NULL);
    lv_obj_set_flex_align(page, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    char payload[96];
    int len = snprintf(payload, sizeof(payload), "WIFI:T:WPA;S:%s;P:%s;;", ap.ssid, ap.password);
    lv_obj_t *qr = lv_qrcode_create(page);
    lv_qrcode_set_size(qr, 230);
    lv_qrcode_set_dark_color(qr, lv_color_black());
    lv_qrcode_set_light_color(qr, lv_color_white());
    lv_obj_set_style_border_color(qr, lv_color_white(), 0);
    lv_obj_set_style_border_width(qr, 8, 0); // marge claire exigée par les lecteurs
    lv_qrcode_update(qr, payload, len);

    char text[160];
    snprintf(text, sizeof(text), "1. Scanner, ou rejoindre %s\nMot de passe : %s\n"
             "2. Ouvrir http://192.168.4.1", ap.ssid, ap.password);
    lv_obj_t *label = ui_label(page, text, COLOR_TEXT, &lv_font_montserrat_16);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    ui_label(page, "Revenir en arriere arrete le hotspot.", COLOR_DORMANT, &lv_font_montserrat_14);
}

void settings_wifi_open(lv_event_t *e)
{
    lv_obj_t *page = shell_open("Wi-Fi (2,4 GHz)");
    if (!page) return;
    s_scan_pending = false;
    s_info = ui_label(page, "", COLOR_TEXT, &lv_font_montserrat_16);

    lv_obj_t *row = lv_obj_create(page);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(row, 12, 0);
    ui_button(row, LV_SYMBOL_REFRESH " Scanner", scan_clicked, NULL);
    ui_button(row, LV_SYMBOL_WIFI " Hotspot + QR", hotspot_clicked, NULL);

    s_list = lv_obj_create(page);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(s_list, 8, 0);

    shell_page_timer(page, wifi_tick, 500);
}
