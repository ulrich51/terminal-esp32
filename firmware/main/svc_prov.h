#pragma once

#include "esp_err.h"

typedef struct {
    char ssid[33];
    char password[13];
} prov_ap_t;

// Hotspot WPA2 (mot de passe aléatoire à chaque session) + portail captif
// sur http://192.168.4.1 pour saisir le réseau Wi-Fi depuis un téléphone.
esp_err_t svc_prov_start(prov_ap_t *out);
void svc_prov_stop(void);
