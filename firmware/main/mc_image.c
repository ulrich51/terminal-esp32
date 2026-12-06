#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "mc_client.h"
#include "mc_image.h"
#include "ui_theme.h"

static const char *TAG = "mc_image";

#define JSON_BUF 24576
#define JPEG_MAX 262144

typedef struct {
    uint8_t *data;
    size_t len, cap;
    bool overflow;
} sink_t;

static esp_err_t on_event(esp_http_client_event_t *evt)
{
    if (evt->event_id != HTTP_EVENT_ON_DATA) return ESP_OK;
    sink_t *sink = evt->user_data;
    if (sink->len + evt->data_len > sink->cap) {
        sink->overflow = true;
        return ESP_OK;
    }
    memcpy(sink->data + sink->len, evt->data, evt->data_len);
    sink->len += evt->data_len;
    return ESP_OK;
}

// Requête authentifiée ; une session expirée (401) est rouverte une fois.
static esp_err_t request_ex(esp_http_client_method_t method, const char *path, const void *body, size_t body_len,
                            const char *content_type, sink_t *sink, int timeout_ms, int *status)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        char url[160];
        snprintf(url, sizeof(url), "http://%s:%d%s", CONFIG_MC_HOST, CONFIG_MC_PORT, path);
        sink->len = 0;
        sink->overflow = false;
        esp_http_client_config_t config = {
            .url = url,
            .method = method,
            .event_handler = on_event,
            .user_data = sink,
            .timeout_ms = timeout_ms,
        };
        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) return ESP_ERR_NO_MEM;
        const char *cookie = mc_session_cookie();
        if (cookie && cookie[0]) esp_http_client_set_header(client, "Cookie", cookie);
        if (body) {
            esp_http_client_set_header(client, "Content-Type", content_type);
            esp_http_client_set_post_field(client, body, body_len);
        }
        esp_err_t err = esp_http_client_perform(client);
        *status = esp_http_client_get_status_code(client);
        esp_http_client_cleanup(client);
        if (err != ESP_OK) return err;
        if (*status == 401 && attempt == 0 && mc_login() == ESP_OK) continue;
        break;
    }
    return ESP_OK;
}

static esp_err_t request(esp_http_client_method_t method, const char *path, const char *body,
                         sink_t *sink, int timeout_ms, int *status)
{
    return request_ex(method, path, body, body ? strlen(body) : 0, "application/json", sink, timeout_ms, status);
}

// Requête JSON : la réponse est analysée puis le tampon libéré.
static cJSON *json_request(esp_http_client_method_t method, const char *path, const char *body, int *status)
{
    sink_t sink = { .cap = JSON_BUF - 1 };
    sink.data = heap_caps_malloc(JSON_BUF, MALLOC_CAP_SPIRAM);
    if (!sink.data) return NULL;
    cJSON *json = NULL;
    if (request(method, path, body, &sink, 10000, status) == ESP_OK) {
        sink.data[sink.len] = '\0';
        json = cJSON_Parse((const char *)sink.data);
    }
    heap_caps_free(sink.data);
    return json;
}

static void copy_text(char *dst, size_t size, const cJSON *item)
{
    if (cJSON_IsString(item) && item->valuestring) {
        snprintf(dst, size, "%s", item->valuestring);
    }
}

static esp_err_t fetch_list(const char *path, const char *key, mc_image_list_t *list)
{
    int status = 0;
    cJSON *json = json_request(HTTP_METHOD_GET, path, NULL, &status);
    if (!json) return ESP_FAIL;
    const cJSON *items = cJSON_GetObjectItem(json, key);
    list->count = 0;
    list->names[0] = '\0';
    size_t used = 0;
    const cJSON *item;
    cJSON_ArrayForEach(item, items) {
        if (list->count >= MC_IMAGE_CHOICES) break;
        const cJSON *id = cJSON_GetObjectItem(item, "id");
        const cJSON *name = cJSON_GetObjectItem(item, "name");
        if (!cJSON_IsString(id) || strlen(id->valuestring) >= MC_IMAGE_ID_LEN) continue;
        char label[40];
        ui_ascii(label, sizeof(label), cJSON_IsString(name) ? name->valuestring : id->valuestring);
        size_t n = strlen(label);
        if (used + n + 2 > sizeof(list->names)) break;
        used += snprintf(list->names + used, sizeof(list->names) - used, "%s%s", list->count ? "\n" : "", label);
        snprintf(list->id[list->count++], MC_IMAGE_ID_LEN, "%s", id->valuestring);
    }
    cJSON_Delete(json);
    return status == 200 && list->count > 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t mc_image_styles(mc_image_list_t *list)
{
    return fetch_list("/api/image-generator/styles", "styles", list);
}

esp_err_t mc_image_models(mc_image_list_t *list)
{
    return fetch_list("/api/image-generator/models", "models", list);
}

esp_err_t mc_image_generate(const char *prompt, const char *style, const char *model,
                            char job[MC_IMAGE_JOB_LEN], char msg[MC_IMAGE_MSG_LEN])
{
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "prompt", prompt);
    cJSON_AddStringToObject(body, "style", style && style[0] ? style : "none");
    if (model && model[0]) cJSON_AddStringToObject(body, "model", model);
    cJSON_AddNumberToObject(body, "width", 512);
    cJSON_AddNumberToObject(body, "height", 512);
    char *text = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (!text) return ESP_ERR_NO_MEM;

    int status = 0;
    cJSON *json = json_request(HTTP_METHOD_POST, "/api/image-generator/generate", text, &status);
    cJSON_free(text);
    if (!json) return ESP_FAIL;
    esp_err_t result = ESP_FAIL;
    const cJSON *id = cJSON_GetObjectItem(json, "job_id");
    if (status == 200 && cJSON_IsString(id)) {
        snprintf(job, MC_IMAGE_JOB_LEN, "%s", id->valuestring);
        result = ESP_OK;
    } else {
        copy_text(msg, MC_IMAGE_MSG_LEN, cJSON_GetObjectItem(json, "error"));
    }
    cJSON_Delete(json);
    return result;
}

esp_err_t mc_image_status(const char *job, mc_image_state_t *state, char msg[MC_IMAGE_MSG_LEN])
{
    char path[128];
    snprintf(path, sizeof(path), "/api/image-generator/status?job_id=%s", job);
    int status = 0;
    cJSON *json = json_request(HTTP_METHOD_GET, path, NULL, &status);
    if (!json) return ESP_FAIL;
    esp_err_t result = ESP_OK;
    const cJSON *error = cJSON_GetObjectItem(json, "error");
    const cJSON *st = cJSON_GetObjectItem(json, "state");
    if (!cJSON_IsString(st)) st = cJSON_GetObjectItem(json, "status");
    const char *name = cJSON_IsString(st) ? st->valuestring : "";
    if (status != 200 || (cJSON_IsString(error) && !name[0])) {
        copy_text(msg, MC_IMAGE_MSG_LEN, error);
        result = ESP_FAIL;
    } else if (!strcmp(name, "succeeded")) {
        *state = MC_IMAGE_DONE;
    } else if (!strcmp(name, "failed")) {
        *state = MC_IMAGE_FAILED;
        copy_text(msg, MC_IMAGE_MSG_LEN, error);
        copy_text(msg, MC_IMAGE_MSG_LEN, cJSON_GetObjectItem(json, "message"));
    } else if (!strcmp(name, "cancelled")) {
        *state = MC_IMAGE_CANCELLED;
    } else {
        *state = MC_IMAGE_PENDING;
        const cJSON *message = cJSON_GetObjectItem(json, "message");
        if (!strcmp(name, "queued") && cJSON_IsString(message)) {
            copy_text(msg, MC_IMAGE_MSG_LEN, message);
        } else {
            snprintf(msg, MC_IMAGE_MSG_LEN, "Generation en cours...");
        }
    }
    cJSON_Delete(json);
    return result;
}

esp_err_t mc_image_cancel(const char *job)
{
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "job_id", job);
    char *text = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    if (!text) return ESP_ERR_NO_MEM;
    int status = 0;
    cJSON *json = json_request(HTTP_METHOD_POST, "/api/image-generator/cancel", text, &status);
    cJSON_free(text);
    cJSON_Delete(json);
    return status == 200 ? ESP_OK : ESP_FAIL;
}

esp_err_t mc_image_latest(char id[MC_IMAGE_JOB_LEN])
{
    // Liste potentiellement longue : on ne lit que le premier identifiant, sans
    // exiger un JSON complet.
    sink_t sink = { .cap = JSON_BUF - 1 };
    sink.data = heap_caps_malloc(JSON_BUF, MALLOC_CAP_SPIRAM);
    if (!sink.data) return ESP_ERR_NO_MEM;
    int status = 0;
    esp_err_t err = request(HTTP_METHOD_GET, "/api/image-generator/gallery", NULL, &sink, 10000, &status);
    esp_err_t result = ESP_FAIL;
    if (err == ESP_OK && status == 200) {
        sink.data[sink.len] = '\0';
        const char *p = strstr((const char *)sink.data, "\"id\"");
        if (p) p = strchr(p + 4, ':');
        if (p) p = strchr(p, '"');
        if (p) {
            p++;
            size_t n = strcspn(p, "\"");
            if (n > 0 && n < MC_IMAGE_JOB_LEN) {
                memcpy(id, p, n);
                id[n] = '\0';
                result = ESP_OK;
            }
        }
    }
    heap_caps_free(sink.data);
    return result;
}

esp_err_t mc_image_fetch(const char *ref, bool gallery, uint8_t **jpeg, size_t *len)
{
    char path[128];
    snprintf(path, sizeof(path), "/api/kiosk/image/%s%s", gallery ? "gallery/" : "", ref);
    sink_t sink = { .cap = JPEG_MAX };
    sink.data = heap_caps_malloc(JPEG_MAX, MALLOC_CAP_SPIRAM);
    if (!sink.data) return ESP_ERR_NO_MEM;
    int status = 0;
    esp_err_t err = request(HTTP_METHOD_GET, path, NULL, &sink, 30000, &status);
    if (err != ESP_OK || status != 200 || sink.overflow || sink.len < 100) {
        ESP_LOGW(TAG, "Image: err=%s HTTP %d len=%u overflow=%d", esp_err_to_name(err), status,
                 (unsigned)sink.len, sink.overflow);
        heap_caps_free(sink.data);
        return err != ESP_OK ? err : ESP_FAIL;
    }
    *jpeg = sink.data;
    *len = sink.len;
    return ESP_OK;
}

esp_err_t mc_image_transcribe(const int16_t *pcm, size_t samples, char *text, size_t size)
{
    text[0] = '\0';
    sink_t sink = { .cap = 2047 };
    sink.data = heap_caps_malloc(2048, MALLOC_CAP_SPIRAM);
    if (!sink.data) return ESP_ERR_NO_MEM;
    int status = 0;
    esp_err_t err = request_ex(HTTP_METHOD_POST, "/api/kiosk/stt", pcm, samples * sizeof(int16_t),
                               "application/octet-stream", &sink, 40000, &status);
    if (err == ESP_OK && status == 200 && !sink.overflow) {
        sink.data[sink.len] = '\0';
        cJSON *json = cJSON_Parse((const char *)sink.data);
        if (json) copy_text(text, size, cJSON_GetObjectItem(json, "text"));
        cJSON_Delete(json);
        ESP_LOGI(TAG, "Dictee : %u echantillons -> \"%s\"", (unsigned)samples, text);
    } else {
        ESP_LOGW(TAG, "Dictee : echec (%s, HTTP %d)", esp_err_to_name(err), status);
        err = ESP_FAIL;
    }
    heap_caps_free(sink.data);
    return err;
}
