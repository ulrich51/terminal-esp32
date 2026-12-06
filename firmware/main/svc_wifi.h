#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_wifi_types.h"

#define WIFI_SCAN_MAX 20

typedef struct {
    bool connected;
    char ssid[33];
    char ip[16];
    int rssi;
    uint8_t mac[6];
} wifi_info_t;

typedef enum {
    SCAN_IDLE,
    SCAN_RUNNING,
    SCAN_DONE,
    SCAN_FAILED,
} wifi_scan_state_t;

// Démarre le Wi-Fi station (2,4 GHz) avec les identifiants enregistrés et
// reconnecte automatiquement. Ne bloque pas.
esp_err_t svc_wifi_start(void);
bool svc_wifi_wait_connected(uint32_t timeout_ms);
void svc_wifi_get_info(wifi_info_t *out);

// Scan en tâche de fond ; l'interface suit l'état par scrutation.
void svc_wifi_scan_start(void);
wifi_scan_state_t svc_wifi_scan_state(void);
const wifi_ap_record_t *svc_wifi_scan_results(uint16_t *count);

// Enregistre les identifiants puis redémarre pour repartir proprement
// (tunnel WireGuard et session compris).
void svc_wifi_save_and_restart(const char *ssid, const char *pass);

// Coupe l'économie d'énergie du modem le temps d'une conversation : elle
// ajoute jusqu'à une centaine de millisecondes par aller-retour.
void svc_wifi_low_latency(bool on);

// Suspend la station (mode hotspot) ou la relance.
void svc_wifi_suspend(bool suspend);
