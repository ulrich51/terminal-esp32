#include <string.h>
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "cJSON.h"
#include "sdkconfig.h"
#include "mc_client.h"

static const char *TAG = "mc_client";

static EventGroupHandle_t s_wifi_eg;
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

// Cookie de session "mc_auth=<expiry>.<sig>" renvoyé par /api/login (voir
// server/auth.py côté Mission Control) — réutilisé tel quel sur chaque GET,
// comme le ferait un navigateur. Pas de TLS ici (LAN local, HTTP simple,
// cf. Kconfig MC_HOST : cible une instance qui écoute sur 0.0.0.0, pas la
// tour qui ne fait que du loopback+Tailscale).
static char s_cookie[96] = {0};

// Tampon de réponse HTTP — le payload /api/kiosk/summary est conçu petit
// (voir server/server.py:kiosk_summary) justement pour tenir ici sans
// flux ni pagination côté ESP32.
#define MC_HTTP_BUF_SIZE 16384
static char s_http_buf[MC_HTTP_BUF_SIZE];
static int s_http_len;

static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                                int32_t event_id, void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        ESP_LOGW(TAG, "Wi-Fi déconnecté, nouvelle tentative");
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(s_wifi_eg, WIFI_CONNECTED_BIT);
    }
}

esp_err_t mc_wifi_start(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    s_wifi_eg = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    wifi_config_t wifi_config = {0};
    strlcpy((char *)wifi_config.sta.ssid, CONFIG_MC_WIFI_SSID, sizeof(wifi_config.sta.ssid));
    strlcpy((char *)wifi_config.sta.password, CONFIG_MC_WIFI_PASSWORD, sizeof(wifi_config.sta.password));
    wifi_config.sta.threshold.authmode = strlen(CONFIG_MC_WIFI_PASSWORD) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Connexion à %s...", CONFIG_MC_WIFI_SSID);
    EventBits_t bits = xEventGroupWaitBits(s_wifi_eg, WIFI_CONNECTED_BIT, pdFALSE, pdFALSE, pdMS_TO_TICKS(20000));
    if (!(bits & WIFI_CONNECTED_BIT)) {
        ESP_LOGE(TAG, "Wi-Fi non connecté après 20s");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Wi-Fi connecté");
    return ESP_OK;
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    switch (evt->event_id) {
    case HTTP_EVENT_ON_HEADER:
        if (strcasecmp(evt->header_key, "Set-Cookie") == 0) {
            // "mc_auth=<expiry>.<sig>; Max-Age=...; Path=/; HttpOnly; Secure; SameSite=Strict"
            // on ne garde que le premier segment "nom=valeur".
            const char *semi = strchr(evt->header_value, ';');
            size_t len = semi ? (size_t)(semi - evt->header_value) : strlen(evt->header_value);
            if (len >= sizeof(s_cookie)) len = sizeof(s_cookie) - 1;
            memcpy(s_cookie, evt->header_value, len);
            s_cookie[len] = '\0';
        }
        break;
    case HTTP_EVENT_ON_DATA:
        if (s_http_len + evt->data_len < MC_HTTP_BUF_SIZE) {
            memcpy(s_http_buf + s_http_len, evt->data, evt->data_len);
            s_http_len += evt->data_len;
        }
        break;
    default:
        break;
    }
    return ESP_OK;
}

esp_err_t mc_login(void)
{
    char url[96];
    snprintf(url, sizeof(url), "http://%s:%d/api/login", CONFIG_MC_HOST, CONFIG_MC_PORT);

    char body[192];
    int body_len = snprintf(body, sizeof(body), "{\"password\":\"%s\"}", CONFIG_MC_LOGIN_PASSWORD);

    s_http_len = 0;
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .event_handler = http_event_handler,
        .timeout_ms = 8000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_post_field(client, body, body_len);

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Login: erreur réseau %s", esp_err_to_name(err));
        return err;
    }
    if (status != 200) {
        ESP_LOGE(TAG, "Login: HTTP %d (mot de passe incorrect ou aucun mot de passe serveur)", status);
        return ESP_FAIL;
    }
    if (s_cookie[0] == '\0') {
        ESP_LOGE(TAG, "Login: pas de cookie reçu");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Login OK, session ouverte");
    return ESP_OK;
}

static void copy_string(const cJSON *obj, const char *key, char *dst, size_t size)
{
    const cJSON *v = cJSON_GetObjectItem(obj, key);
    if (cJSON_IsString(v)) strlcpy(dst, v->valuestring, size);
}

static esp_err_t do_fetch_summary(mc_summary_t *out, int *out_status)
{
    char url[96];
    snprintf(url, sizeof(url), "http://%s:%d/api/kiosk/summary", CONFIG_MC_HOST, CONFIG_MC_PORT);

    s_http_len = 0;
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .event_handler = http_event_handler,
        .timeout_ms = 8000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (s_cookie[0]) {
        esp_http_client_set_header(client, "Cookie", s_cookie);
    }

    esp_err_t err = esp_http_client_perform(client);
    *out_status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (err != ESP_OK) return err;
    if (*out_status != 200) return ESP_OK; // code transporté dans *out_status

    s_http_buf[s_http_len < MC_HTTP_BUF_SIZE ? s_http_len : MC_HTTP_BUF_SIZE - 1] = '\0';
    cJSON *root = cJSON_Parse(s_http_buf);
    if (!root) {
        ESP_LOGE(TAG, "Réponse JSON illisible");
        return ESP_FAIL;
    }

    memset(out, 0, sizeof(*out));
    out->project_count = cJSON_GetObjectItem(root, "project_count")->valueint;
    out->github_radar_watching = cJSON_GetObjectItem(root, "github_radar_watching")->valueint;

    cJSON *gen = cJSON_GetObjectItem(root, "generated_at");
    if (cJSON_IsString(gen)) strlcpy(out->generated_at, gen->valuestring, sizeof(out->generated_at));

    cJSON *statuses = cJSON_GetObjectItem(root, "status_counts");
    if (statuses) {
        cJSON *a = cJSON_GetObjectItem(statuses, "ACTIF");
        cJSON *r = cJSON_GetObjectItem(statuses, "RALENTI");
        cJSON *d = cJSON_GetObjectItem(statuses, "DORMANT");
        out->status_actif = a ? a->valueint : 0;
        out->status_ralenti = r ? r->valueint : 0;
        out->status_dormant = d ? d->valueint : 0;
    }

    cJSON *pinned = cJSON_GetObjectItem(root, "pinned");
    if (cJSON_IsArray(pinned)) {
        int i = 0;
        cJSON *item;
        cJSON_ArrayForEach(item, pinned) {
            if (i >= MC_MAX_PINNED) break;
            cJSON *name = cJSON_GetObjectItem(item, "name");
            cJSON *category = cJSON_GetObjectItem(item, "category");
            cJSON *status = cJSON_GetObjectItem(item, "status");
            if (cJSON_IsString(name)) strlcpy(out->pinned[i].name, name->valuestring, MC_NAME_LEN);
            if (cJSON_IsString(category)) strlcpy(out->pinned[i].category, category->valuestring, MC_CATEGORY_LEN);
            if (cJSON_IsString(status)) strlcpy(out->pinned[i].status, status->valuestring, sizeof(out->pinned[i].status));
            copy_string(item, "description", out->pinned[i].description, MC_DESC_LEN);
            copy_string(item, "last_commit_date", out->pinned[i].last_commit_date, sizeof(out->pinned[i].last_commit_date));
            copy_string(item, "last_commit_message", out->pinned[i].last_commit_message, MC_COMMIT_LEN);
            i++;
        }
        out->pinned_count = i;
    }

    cJSON *widgets = cJSON_GetObjectItem(root, "widgets");
    if (cJSON_IsArray(widgets)) {
        cJSON *item;
        cJSON_ArrayForEach(item, widgets) {
            cJSON *type = cJSON_GetObjectItem(item, "type");
            if (!cJSON_IsString(type) || strcmp(type->valuestring, "weather") != 0) continue;
            cJSON *city = cJSON_GetObjectItem(item, "city");
            cJSON *temp = cJSON_GetObjectItem(item, "temp");
            cJSON *icon = cJSON_GetObjectItem(item, "icon");
            if (cJSON_IsString(city)) strlcpy(out->widget_weather_city, city->valuestring, sizeof(out->widget_weather_city));
            if (cJSON_IsNumber(temp)) out->widget_weather_temp = temp->valueint;
            if (cJSON_IsString(icon)) strlcpy(out->widget_weather_icon, icon->valuestring, sizeof(out->widget_weather_icon));
            out->widget_weather_present = true;
        }
    }

    cJSON_Delete(root);
    return ESP_OK;
}

esp_err_t mc_fetch_summary(mc_summary_t *out)
{
    int status = 0;
    esp_err_t err = do_fetch_summary(out, &status);
    if (err != ESP_OK) return err;

    if (status == 401) {
        ESP_LOGW(TAG, "Session expirée, nouvelle tentative de login");
        if (mc_login() != ESP_OK) return ESP_FAIL;
        err = do_fetch_summary(out, &status);
        if (err != ESP_OK) return err;
    }
    if (status != 200) {
        ESP_LOGE(TAG, "GET /api/kiosk/summary: HTTP %d", status);
        return ESP_FAIL;
    }
    return ESP_OK;
}

const char *mc_session_cookie(void)
{
    return s_cookie;
}

// Requête sans corps ; la réponse reste dans s_http_buf, terminée par '\0'.
static esp_err_t simple_request(esp_http_client_method_t method, const char *path, int *out_status)
{
    char url[96];
    snprintf(url, sizeof(url), "http://%s:%d%s", CONFIG_MC_HOST, CONFIG_MC_PORT, path);

    s_http_len = 0;
    esp_http_client_config_t config = {
        .url = url,
        .method = method,
        .event_handler = http_event_handler,
        .timeout_ms = 8000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (s_cookie[0]) {
        esp_http_client_set_header(client, "Cookie", s_cookie);
    }
    esp_err_t err = esp_http_client_perform(client);
    *out_status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    s_http_buf[s_http_len < MC_HTTP_BUF_SIZE ? s_http_len : MC_HTTP_BUF_SIZE - 1] = '\0';
    return err;
}

esp_err_t mc_rescan(void)
{
    int status = 0;
    esp_err_t err = simple_request(HTTP_METHOD_POST, "/api/rescan", &status);
    if (err == ESP_OK && status == 401 && mc_login() == ESP_OK) {
        err = simple_request(HTTP_METHOD_POST, "/api/rescan", &status);
    }
    if (err != ESP_OK) return err;
    if (status != 200) {
        ESP_LOGE(TAG, "POST /api/rescan: HTTP %d", status);
        return ESP_FAIL;
    }

    for (int i = 0; i < 30; i++) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        err = simple_request(HTTP_METHOD_GET, "/api/rescan/status", &status);
        if (err != ESP_OK || status != 200) continue;
        cJSON *root = cJSON_Parse(s_http_buf);
        bool done = root && cJSON_IsFalse(cJSON_GetObjectItem(root, "running"));
        cJSON_Delete(root);
        if (done) return ESP_OK;
    }
    return ESP_ERR_TIMEOUT;
}
