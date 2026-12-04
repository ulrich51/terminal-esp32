#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "mc_client.h"
#include "mc_ota.h"
#include "mc_ui.h"
#include "mc_wg.h"
#include "sdkconfig.h"

static const char *TAG = "mc_kiosk";

static TaskHandle_t s_poll_task;

// Appelé depuis la tâche LVGL : réveille seulement la tâche de polling.
static void request_rescan(void)
{
    if (s_poll_task) xTaskNotifyGive(s_poll_task);
}

static void poll_task(void *arg)
{
    bool logged_in = false;
    static mc_summary_t summary; // trop gros pour la pile de la tâche
    bool rescan_requested = false;

    while (1) {
        esp_err_t err = ESP_OK;
        if (!logged_in) {
            err = mc_login();
            logged_in = (err == ESP_OK);
        }
        if (logged_in && rescan_requested) {
            bsp_display_lock(0);
            mc_ui_show_notice("rescan...");
            bsp_display_unlock();
            if (mc_rescan() != ESP_OK) ESP_LOGW(TAG, "Rescan KO ou trop long");
        }
        if (logged_in) {
            err = mc_fetch_summary(&summary);
            if (err != ESP_OK) {
                logged_in = false; // mc_fetch_summary a déjà retenté un login une fois
            }
        }

        bsp_display_lock(0);
        if (err == ESP_OK && logged_in) {
            mc_ui_update(&summary);
        } else {
            mc_ui_show_error("Mission Control inaccessible — vérifier Wi-Fi, hôte, mot de passe.");
        }
        bsp_display_unlock();

        if (err == ESP_OK && logged_in) {
            mc_ota_mark_valid();
            mc_ota_check();
        }

        // Dort jusqu'au prochain poll, ou moins si un rescan est demandé.
        rescan_requested = ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CONFIG_MC_POLL_INTERVAL_SECONDS * 1000)) > 0;
    }
}

void app_main(void)
{
    bsp_display_start();
    bsp_display_lock(0);
    mc_ui_build(request_rescan);
    bsp_display_unlock();

    if (mc_wifi_start() != ESP_OK) {
        bsp_display_lock(0);
        mc_ui_show_error("Wi-Fi introuvable — vérifier SSID/mot de passe (idf.py menuconfig).");
        bsp_display_unlock();
        ESP_LOGE(TAG, "Wi-Fi KO, arrêt du polling");
        return;
    }

    if (mc_wg_connect() != ESP_OK) {
        bsp_display_lock(0);
        mc_ui_show_error("Tunnel WireGuard KO — vérifier clés/endpoint (idf.py menuconfig).");
        bsp_display_unlock();
        ESP_LOGW(TAG, "WireGuard KO, tentative de polling direct malgré tout");
    }

    xTaskCreate(poll_task, "mc_poll", 8192, NULL, 5, &s_poll_task);
}
