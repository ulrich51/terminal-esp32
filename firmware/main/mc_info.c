#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "mc_client.h"
#include "mc_info.h"

static const char *TAG = "mc_info";

#define INFO_BUF 32768

typedef struct {
    char *data;
    size_t len;
    bool overflow;
} sink_t;

static esp_err_t on_event(esp_http_client_event_t *evt)
{
    if (evt->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    sink_t *sink = evt->user_data;
    if (sink->len + evt->data_len >= INFO_BUF) {
        sink->overflow = true;
        return ESP_OK;
    }
    memcpy(sink->data + sink->len, evt->data, evt->data_len);
    sink->len += evt->data_len;
    return ESP_OK;
}

cJSON *mc_info_get(const char *path)
{
    sink_t sink = { .data = heap_caps_malloc(INFO_BUF, MALLOC_CAP_SPIRAM) };
    if (!sink.data) return NULL;
    int status = 0;
    for (int attempt = 0; attempt < 2; attempt++) {
        char url[160];
        snprintf(url, sizeof(url), "http://%s:%d%s", CONFIG_MC_HOST, CONFIG_MC_PORT, path);
        sink.len = 0;
        sink.overflow = false;
        esp_http_client_config_t config = {
            .url = url,
            .event_handler = on_event,
            .user_data = &sink,
            .timeout_ms = 25000, // le serveur peut interroger Google News ou llmfit
        };
        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) break;
        const char *cookie = mc_session_cookie();
        if (cookie && cookie[0]) esp_http_client_set_header(client, "Cookie", cookie);
        esp_err_t err = esp_http_client_perform(client);
        status = esp_http_client_get_status_code(client);
        esp_http_client_cleanup(client);
        if (err != ESP_OK) {
            status = 0;
            break;
        }
        if (status == 401 && attempt == 0 && mc_login() == ESP_OK) continue;
        break;
    }
    cJSON *json = NULL;
    if (status == 200 && !sink.overflow) {
        sink.data[sink.len] = '\0';
        json = cJSON_Parse(sink.data);
    } else {
        ESP_LOGW(TAG, "%s : HTTP %d overflow=%d", path, status, sink.overflow);
    }
    heap_caps_free(sink.data);
    return json;
}
