#include <string.h>
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_wireguard.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mc_wg.h"

static const char *TAG = "mc_wg";
static wireguard_ctx_t s_wg_ctx;

// esp_wireguard a besoin d'une horloge correcte pour valider le handshake
// (il ne la synchronise pas lui-même) — attente bloquante, raisonnable au
// boot puisque le Wi-Fi est déjà up à ce stade.
static esp_err_t sync_time(void)
{
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&config);
    esp_err_t err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(10000));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SNTP sync échouée (%s) — le handshake WireGuard va probablement échouer", esp_err_to_name(err));
    }
    return err;
}

esp_err_t mc_wg_connect(void)
{
#if !CONFIG_MC_WG_ENABLE
    return ESP_OK;
#else
    esp_err_t err = sync_time();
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
