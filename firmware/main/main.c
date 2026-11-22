#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "mc_client.h"
#include "mc_ui.h"
#include "mc_wg.h"
#include "sdkconfig.h"

static const char *TAG = "mc_kiosk";

static void poll_task(void *arg)
{
    bool logged_in = false;
    mc_summary_t summary;

    while (1) {
        esp_err_t err = ESP_OK;
        if (!logged_in) {
            err = mc_login();
            logged_in = (err == ESP_OK);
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

        vTaskDelay(pdMS_TO_TICKS(CONFIG_MC_POLL_INTERVAL_SECONDS * 1000));
    }
}

void app_main(void)
{
    bsp_display_start();
    bsp_display_lock(0);
    mc_ui_build();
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

    xTaskCreate(poll_task, "mc_poll", 8192, NULL, 5, NULL);
}
