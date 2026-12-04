#include <string.h>
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_wireguard.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mc_wg.h"
#include "svc_rtc.h"
#include "svc_settings.h"

static const char *TAG = "mc_wg";
static wireguard_ctx_t s_wg_ctx;

// esp_wireguard a besoin d'une horloge correcte pour valider le handshake
// (il ne la synchronise pas lui-même). La RTC suffit si le réseau NTP ne
// répond pas ou si l'heure automatique est désactivée ; sinon
// ESP_ERR_NOT_FINISHED demande un nouvel essai.
static esp_err_t sync_time(void)
{
    if (!settings_time_auto() && svc_rtc_time_valid()) return ESP_OK;
    if (svc_rtc_sntp_start() == ESP_OK &&
        esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000)) == ESP_OK) {
        // RTC non réglée et heure manuelle choisie : une seule synchro.
        if (!settings_time_auto()) svc_rtc_sntp_stop();
        return ESP_OK;
    }
    ESP_LOGW(TAG, "Synchro SNTP sans réponse");
    return svc_rtc_time_valid() ? ESP_OK : ESP_ERR_NOT_FINISHED;
}

esp_err_t mc_wg_connect(void)
{
    esp_err_t err = sync_time();
#if !CONFIG_MC_WG_ENABLE
    return err;
#else
    if (err != ESP_OK) {
        return err;
    }

    wireguard_config_t wg_config = ESP_WIREGUARD_CONFIG_DEFAULT();
    wg_config.private_key = CONFIG_MC_WG_PRIVATE_KEY;
    wg_config.listen_port = 51820;
    wg_config.public_key = CONFIG_MC_WG_SERVER_PUBLIC_KEY;
    wg_config.allowed_ip = CONFIG_MC_WG_LOCAL_IP;
    wg_config.allowed_ip_mask = "255.255.255.0";
    wg_config.endpoint = CONFIG_MC_WG_SERVER_ENDPOINT;
    wg_config.port = CONFIG_MC_WG_SERVER_PORT;

    memset(&s_wg_ctx, 0, sizeof(s_wg_ctx));
    err = esp_wireguard_init(&wg_config, &s_wg_ctx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wireguard_init: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_wireguard_connect(&s_wg_ctx);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wireguard_connect: %s", esp_err_to_name(err));
        return err;
    }

    // Le handshake prend quelques secondes — on attend avant de rendre la
    // main, pour que mc_client puisse parler à MC_HOST (10.66.0.1) tout de
    // suite après ce retour.
    for (int i = 0; i < 20; i++) {
        if (esp_wireguardif_peer_is_up(&s_wg_ctx) == ESP_OK) {
            ESP_LOGI(TAG, "Tunnel WireGuard établi vers %s:%d", CONFIG_MC_WG_SERVER_ENDPOINT, CONFIG_MC_WG_SERVER_PORT);
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }

    ESP_LOGW(TAG, "Tunnel WireGuard pas encore up après 10s — on continue, mc_client réessaiera");
    return ESP_OK;
#endif
}
