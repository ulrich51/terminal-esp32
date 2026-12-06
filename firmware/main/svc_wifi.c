#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "mc_ota.h"
#include "svc_settings.h"
#include "svc_wifi.h"

#define CONNECTED_BIT BIT0

static const char *TAG = "wifi";
static EventGroupHandle_t s_events;
static esp_netif_t *s_sta;
static bool s_configured;
static volatile bool s_suspended;
static volatile wifi_scan_state_t s_scan_state;
static wifi_ap_record_t s_results[WIFI_SCAN_MAX];
static uint16_t s_result_count;

static bool may_connect(void)
{
    return s_configured && !s_suspended && s_scan_state != SCAN_RUNNING;
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (may_connect()) esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_events, CONNECTED_BIT);
        if (may_connect()) {
            const wifi_event_sta_disconnected_t *d = data;
            ESP_LOGW(TAG, "Déconnecté (motif %d, signal %d dBm), nouvelle tentative",
                     d ? d->reason : 0, d ? d->rssi : 0);
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ESP_LOGI(TAG, "Connecté");
        xEventGroupSetBits(s_events, CONNECTED_BIT);
    }
}

esp_err_t svc_wifi_start(void)
{
    s_events = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    s_sta = esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &on_event, NULL));
    // La NVS "settings" est la référence : le pilote ne garde pas sa copie.
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));

    wifi_config_t cfg = {0};
    char ssid[SETTINGS_SSID_LEN], pass[SETTINGS_PASS_LEN];
    s_configured = settings_wifi_get(ssid, sizeof(ssid), pass, sizeof(pass));
    if (s_configured) {
        // memcpy : un SSID de 32 caractères occupe tout le champ, sans '\0'.
        memcpy(cfg.sta.ssid, ssid, strnlen(ssid, sizeof(cfg.sta.ssid)));
        memcpy(cfg.sta.password, pass, strnlen(pass, sizeof(cfg.sta.password)));
        cfg.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        // Plusieurs bornes (répéteur, mesh) : scan complet, la plus forte gagne.
        cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
        cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_config(WIFI_IF_STA, &cfg));
        ESP_LOGI(TAG, "Connexion à %s...", ssid);
    } else {
        ESP_LOGW(TAG, "Aucun réseau enregistré : passer par Réglages > Wi-Fi");
    }
    esp_err_t err = esp_wifi_start();
    // Puissance d'émission maximale (unités de 0,25 dBm : 80 = 20 dBm).
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_max_tx_power(80));
    return err;
}

bool svc_wifi_wait_connected(uint32_t timeout_ms)
{
    return xEventGroupWaitBits(s_events, CONNECTED_BIT, pdFALSE, pdFALSE,
                               pdMS_TO_TICKS(timeout_ms)) & CONNECTED_BIT;
}

void svc_wifi_get_info(wifi_info_t *out)
{
    memset(out, 0, sizeof(*out));
    esp_read_mac(out->mac, ESP_MAC_WIFI_STA);
    if (!s_events || !(xEventGroupGetBits(s_events) & CONNECTED_BIT)) return;

    wifi_ap_record_t ap;
    esp_netif_ip_info_t ip;
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return;
    out->connected = true;
    out->rssi = ap.rssi;
    snprintf(out->ssid, sizeof(out->ssid), "%s", (const char *)ap.ssid);
    if (esp_netif_get_ip_info(s_sta, &ip) == ESP_OK) {
        snprintf(out->ip, sizeof(out->ip), IPSTR, IP2STR(&ip.ip));
    }
}

static void scan_task(void *arg)
{
    // Une tentative de connexion en cours ferait échouer le scan.
    bool was_connected = xEventGroupGetBits(s_events) & CONNECTED_BIT;
    if (!was_connected) esp_wifi_disconnect();

    esp_err_t err = esp_wifi_scan_start(NULL, true);
    uint16_t count = WIFI_SCAN_MAX;
    if (err == ESP_OK) err = esp_wifi_scan_get_ap_records(&count, s_results);
    s_result_count = err == ESP_OK ? count : 0;
    if (err != ESP_OK) ESP_LOGW(TAG, "Scan : %s", esp_err_to_name(err));
    else ESP_LOGI(TAG, "Scan : %u réseaux", count);
    s_scan_state = err == ESP_OK ? SCAN_DONE : SCAN_FAILED;

    if (!(xEventGroupGetBits(s_events) & CONNECTED_BIT) && may_connect()) esp_wifi_connect();
    vTaskDelete(NULL);
}

void svc_wifi_scan_start(void)
{
    if (s_scan_state == SCAN_RUNNING) return;
    s_scan_state = SCAN_RUNNING;
    if (xTaskCreate(scan_task, "wifi_scan", 4096, NULL, 4, NULL) != pdPASS) {
        s_scan_state = SCAN_FAILED;
    }
}

wifi_scan_state_t svc_wifi_scan_state(void)
{
    return s_scan_state;
}

const wifi_ap_record_t *svc_wifi_scan_results(uint16_t *count)
{
    *count = s_result_count;
    return s_results;
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500)); // laisse l'écran / la page web répondre
    // Redémarrage demandé depuis une interface qui fonctionne : une image
    // fraîchement installée ne doit pas être annulée par ce reboot.
    mc_ota_mark_valid();
    esp_restart();
}

void svc_wifi_save_and_restart(const char *ssid, const char *pass)
{
    esp_err_t err = settings_wifi_set(ssid, pass);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Enregistrement impossible : %s", esp_err_to_name(err));
        return;
    }
    xTaskCreate(restart_task, "restart", 4096, NULL, 5, NULL);
}

void svc_wifi_suspend(bool suspend)
{
    s_suspended = suspend;
    if (suspend) {
        esp_wifi_disconnect();
    } else if (may_connect()) {
        esp_wifi_connect();
    }
}

void svc_wifi_low_latency(bool on)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_wifi_set_ps(on ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM));
}
