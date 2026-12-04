#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "bsp/esp-bsp.h"
#include "sdkconfig.h"
#include "mc_client.h"
#include "mc_ota.h"
#include "mc_ui.h"

static const char *TAG = "mc_ota";

#define OTA_CHUNK 4096
// Après un échec, délai avant de retenter la même version : chaque essai
// efface et réécrit le slot, un essai par poll userait la flash.
#define OTA_RETRY_US (3600LL * 1000000)

void mc_ota_mark_valid(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ota_mark_app_valid_cancel_rollback());
        ESP_LOGI(TAG, "Image %s validée", esp_app_get_description()->version);
    }
}

static esp_http_client_handle_t open_get(const char *path, int64_t *out_len)
{
    char url[96];
    snprintf(url, sizeof(url), "http://%s:%d%s", CONFIG_MC_HOST, CONFIG_MC_PORT, path);
    esp_http_client_config_t config = { .url = url, .timeout_ms = 15000 };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return NULL;
    esp_http_client_set_header(client, "Cookie", mc_session_cookie());
    if (esp_http_client_open(client, 0) != ESP_OK) {
        esp_http_client_cleanup(client);
        return NULL;
    }
    *out_len = esp_http_client_fetch_headers(client);
    if (esp_http_client_get_status_code(client) != 200) {
        esp_http_client_cleanup(client);
        return NULL;
    }
    return client;
}

// Version proposée par le serveur ; false s'il n'y a rien de publié.
static bool fetch_offer(char *version, size_t size)
{
    int64_t len = 0;
    esp_http_client_handle_t client = open_get("/api/kiosk/firmware", &len);
    if (!client) return false;
    char body[256];
    int n = esp_http_client_read_response(client, body, sizeof(body) - 1);
    esp_http_client_cleanup(client);
    if (n <= 0) return false;
    body[n] = '\0';
    cJSON *root = cJSON_Parse(body);
    const cJSON *v = root ? cJSON_GetObjectItem(root, "version") : NULL;
    bool ok = cJSON_IsString(v) && v->valuestring[0];
    if (ok) strlcpy(version, v->valuestring, size);
    cJSON_Delete(root);
    return ok;
}

// Une version déjà annulée par le rollback n'est pas réinstallée en boucle.
static bool was_rolled_back(const char *version)
{
    const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
    esp_app_desc_t desc;
    return bad && esp_ota_get_partition_description(bad, &desc) == ESP_OK &&
           strncmp(desc.version, version, sizeof(desc.version)) == 0;
}

// Strictement plus récente (x.y.z) : un build flashé par USB n'est jamais
// remplacé par une image publiée plus ancienne. Format illisible : ignorée.
static bool is_newer(const char *offered, const char *running)
{
    int a[3], b[3];
    if (sscanf(offered, "%d.%d.%d", &a[0], &a[1], &a[2]) != 3 ||
        sscanf(running, "%d.%d.%d", &b[0], &b[1], &b[2]) != 3) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return false;
}

static esp_err_t download_and_flash(void)
{
    int64_t total = 0;
    esp_http_client_handle_t client = open_get("/api/kiosk/firmware.bin", &total);
    if (!client) return ESP_FAIL;

    const esp_partition_t *target = esp_ota_get_next_update_partition(NULL);
    char *buf = malloc(OTA_CHUNK);
    if (!target || !buf || total <= 0 || total > target->size) {
        ESP_LOGE(TAG, "Image refusée (taille %lld)", total);
        free(buf);
        esp_http_client_cleanup(client);
        return ESP_FAIL;
    }

    esp_ota_handle_t ota = 0;
    esp_err_t err = esp_ota_begin(target, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    int64_t done = 0;
    while (err == ESP_OK && done < total) {
        int n = esp_http_client_read(client, buf, OTA_CHUNK);
        if (n <= 0) {
            err = ESP_FAIL; // coupure réseau avant la fin
            break;
        }
        err = esp_ota_write(ota, buf, n);
        done += n;
    }
    free(buf);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        if (ota) esp_ota_abort(ota);
        return err;
    }
    err = esp_ota_end(ota); // vérifie le SHA-256 de l'image
    if (err != ESP_OK) return err;
    return esp_ota_set_boot_partition(target);
}

void mc_ota_check(void)
{
    static char failed_version[32];
    static int64_t failed_at;
    char version[32];
    if (!fetch_offer(version, sizeof(version))) return;
    if (!is_newer(version, esp_app_get_description()->version)) return;
    if (strcmp(version, failed_version) == 0 && esp_timer_get_time() - failed_at < OTA_RETRY_US) return;
    if (was_rolled_back(version)) {
        ESP_LOGW(TAG, "Version %s déjà annulée par rollback, ignorée", version);
        return;
    }

    ESP_LOGI(TAG, "Mise à jour %s -> %s", esp_app_get_description()->version, version);
    bsp_display_lock(0);
    mc_ui_show_notice("MAJ firmware...");
    bsp_display_unlock();

    esp_err_t err = download_and_flash();
    if (err == ESP_OK) {
        esp_restart();
    }
    ESP_LOGE(TAG, "OTA échouée : %s", esp_err_to_name(err));
    strlcpy(failed_version, version, sizeof(failed_version));
    failed_at = esp_timer_get_time();
    bsp_display_lock(0);
    mc_ui_show_notice("MAJ echouee");
    bsp_display_unlock();
}
