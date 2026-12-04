#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "svc_prov.h"
#include "svc_settings.h"
#include "svc_wifi.h"

#define PORTAL_IP "192.168.4.1"
#define DNS_PORT 53
#define FORM_MAX 384

static const char *TAG = "prov";
static esp_netif_t *s_ap;
static httpd_handle_t s_http;
static volatile bool s_dns_run;
static volatile bool s_dns_alive;

// ---- DNS captif ----------------------------------------------------------
// Répond à toute requête de type A par l'adresse du portail. Lié à
// l'adresse du hotspot uniquement.

static void dns_task(void *arg)
{
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(DNS_PORT),
        .sin_addr.s_addr = inet_addr(PORTAL_IP),
    };
    const struct timeval timeout = { .tv_usec = 200000 }; // arrêt rapide
    if (sock < 0 || bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        ESP_LOGE(TAG, "DNS captif indisponible");
        s_dns_run = false;
    } else {
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    }

    static const uint8_t answer[] = {
        0xC0, 0x0C,             // nom : renvoi vers la question
        0x00, 0x01, 0x00, 0x01, // type A, classe IN
        0x00, 0x00, 0x00, 0x1E, // TTL 30 s
        0x00, 0x04, 192, 168, 4, 1,
    };
    uint8_t buf[320];
    while (s_dns_run) {
        struct sockaddr_in from;
        socklen_t from_len = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - sizeof(answer), 0, (struct sockaddr *)&from, &from_len);
        // En-tête de 12 octets, requête standard, exactement une question.
        if (n < 17 || (buf[2] & 0xF8) != 0 || buf[4] != 0 || buf[5] != 1) continue;
        int end = 12;
        while (end < n && buf[end] != 0 && buf[end] < 64) end += buf[end] + 1;
        if (end + 5 > n || buf[end] != 0) continue;
        bool is_a = buf[end + 1] == 0 && buf[end + 2] == 1;
        end += 5; // octet nul + type + classe
        buf[2] = 0x84 | (buf[2] & 0x01); // réponse autoritaire
        buf[3] = 0;
        buf[6] = 0;
        buf[7] = is_a ? 1 : 0;
        memset(&buf[8], 0, 4);
        if (is_a) {
            memcpy(buf + end, answer, sizeof(answer));
            end += sizeof(answer);
        }
        sendto(sock, buf, end, 0, (struct sockaddr *)&from, from_len);
    }
    if (sock >= 0) close(sock);
    s_dns_alive = false;
    vTaskDelete(NULL);
}

// ---- Portail HTTP --------------------------------------------------------

static void send_escaped(httpd_req_t *req, const char *text)
{
    for (; *text; text++) {
        const char *rep = *text == '&' ? "&amp;" : *text == '<' ? "&lt;" :
                          *text == '>' ? "&gt;" : *text == '"' ? "&quot;" : NULL;
        if (rep) httpd_resp_sendstr_chunk(req, rep);
        else httpd_resp_send_chunk(req, text, 1);
    }
}

static esp_err_t root_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr_chunk(req,
        "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
        "<title>Wi-Fi du terminal</title><style>body{background:#05070a;color:#d2d6e0;"
        "font:16px sans-serif;padding:16px}input,button{width:100%;box-sizing:border-box;"
        "padding:12px;margin:6px 0 14px;background:#0b0f16;color:#d2d6e0;border:1px solid #22d3ee;"
        "border-radius:6px;font-size:16px}</style><h2>Wi-Fi du terminal (2,4 GHz)</h2>"
        "<form method=post action=/save><label>Réseau<input name=ssid list=nets maxlength=32 required>"
        "</label><datalist id=nets>");
    uint16_t count = 0;
    const wifi_ap_record_t *aps = svc_wifi_scan_results(&count);
    for (int i = 0; svc_wifi_scan_state() == SCAN_DONE && i < count; i++) {
        if (!aps[i].ssid[0]) continue;
        httpd_resp_sendstr_chunk(req, "<option value=\"");
        send_escaped(req, (const char *)aps[i].ssid);
        httpd_resp_sendstr_chunk(req, "\">");
    }
    httpd_resp_sendstr_chunk(req,
        "</datalist><label>Mot de passe<input name=pass type=password maxlength=64></label>"
        "<button>Enregistrer</button></form>");
    return httpd_resp_sendstr_chunk(req, NULL);
}

static int hex_value(char c)
{
    return isdigit((unsigned char)c) ? c - '0' : (tolower((unsigned char)c) - 'a' + 10);
}

// Extrait un champ x-www-form-urlencoded ; false s'il manque ou déborde.
static bool form_field(const char *body, const char *name, char *out, size_t size)
{
    size_t name_len = strlen(name);
    const char *p = body;
    while (p) {
        if (strncmp(p, name, name_len) == 0 && p[name_len] == '=') {
            p += name_len + 1;
            size_t n = 0;
            while (*p && *p != '&') {
                char c = *p++;
                if (c == '+') {
                    c = ' ';
                } else if (c == '%' && isxdigit((unsigned char)p[0]) && isxdigit((unsigned char)p[1])) {
                    c = (char)(hex_value(p[0]) * 16 + hex_value(p[1]));
                    p += 2;
                }
                if (n + 1 >= size) return false;
                out[n++] = c;
            }
            out[n] = '\0';
            return true;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return false;
}

static esp_err_t save_post(httpd_req_t *req)
{
    char body[FORM_MAX];
    if (req->content_len == 0 || req->content_len >= sizeof(body)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Formulaire invalide");
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, body + got, req->content_len - got);
        if (n <= 0) return ESP_FAIL;
        got += n;
    }
    body[got] = '\0';

    char ssid[SETTINGS_SSID_LEN], pass[SETTINGS_PASS_LEN];
    if (!form_field(body, "ssid", ssid, sizeof(ssid)) || !ssid[0] ||
        !form_field(body, "pass", pass, sizeof(pass)) || (pass[0] && strlen(pass) < 8)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                   "Réseau vide ou mot de passe de moins de 8 caractères");
    }
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    esp_err_t err = httpd_resp_sendstr(req, "<meta charset=utf-8><p>Enregistré. Le terminal redémarre.");
    svc_wifi_save_and_restart(ssid, pass);
    return err;
}

// Toute autre URL (sondes /generate_204, /hotspot-detect.html, etc.) est
// redirigée vers le formulaire : c'est ce qui ouvre le portail captif.
static esp_err_t redirect(httpd_req_t *req, httpd_err_code_t code)
{
    httpd_resp_set_status(req, "302 Found");
    httpd_resp_set_hdr(req, "Location", "http://" PORTAL_IP "/");
    return httpd_resp_sendstr(req, "portail");
}

static esp_err_t start_http(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_open_sockets = 4;
    cfg.lru_purge_enable = true;
    esp_err_t err = httpd_start(&s_http, &cfg);
    if (err != ESP_OK) return err;
    const httpd_uri_t root = { .uri = "/", .method = HTTP_GET, .handler = root_get };
    const httpd_uri_t save = { .uri = "/save", .method = HTTP_POST, .handler = save_post };
    httpd_register_uri_handler(s_http, &root);
    httpd_register_uri_handler(s_http, &save);
    httpd_register_err_handler(s_http, HTTPD_404_NOT_FOUND, redirect);
    return ESP_OK;
}

esp_err_t svc_prov_start(prov_ap_t *out)
{
    if (s_http) return ESP_ERR_INVALID_STATE;
    memset(out, 0, sizeof(*out));
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out->ssid, sizeof(out->ssid), "MissionControl-%02X%02X", mac[4], mac[5]);
    // Sans caractères ambigus : le mot de passe peut être recopié à la main.
    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
    for (size_t i = 0; i + 1 < sizeof(out->password); i++) {
        out->password[i] = alphabet[esp_random() % (sizeof(alphabet) - 1)];
    }

    svc_wifi_suspend(true);
    if (!s_ap) s_ap = esp_netif_create_default_wifi_ap(); // 192.168.4.1 par défaut

    wifi_config_t cfg = {
        .ap = { .channel = 1, .max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK },
    };
    memcpy(cfg.ap.ssid, out->ssid, strlen(out->ssid));
    cfg.ap.ssid_len = strlen(out->ssid);
    memcpy(cfg.ap.password, out->password, strlen(out->password));

    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err == ESP_OK) err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    if (err == ESP_OK) err = start_http();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Hotspot impossible : %s", esp_err_to_name(err));
        svc_prov_stop();
        return err;
    }
    // Un scan préalable alimente la liste des réseaux du formulaire.
    svc_wifi_scan_start();
    s_dns_run = s_dns_alive = true;
    if (xTaskCreate(dns_task, "dns", 4096, NULL, 4, NULL) != pdPASS) s_dns_alive = false;
    ESP_LOGI(TAG, "Hotspot %s actif, portail http://" PORTAL_IP, out->ssid);
    return ESP_OK;
}

void svc_prov_stop(void)
{
    s_dns_run = false;
    while (s_dns_alive) vTaskDelay(pdMS_TO_TICKS(50));
    if (s_http) {
        httpd_stop(s_http);
        s_http = NULL;
    }
    esp_wifi_set_mode(WIFI_MODE_STA);
    svc_wifi_suspend(false);
    ESP_LOGI(TAG, "Hotspot arrêté");
}
