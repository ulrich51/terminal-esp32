#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#define SETTINGS_SSID_LEN 33
#define SETTINGS_PASS_LEN 65

// Réglages persistants (NVS). settings_init() initialise la NVS et doit
// précéder tout autre service.
esp_err_t settings_init(void);

int settings_volume(void);     // 0-100, par pas de 5
int settings_brightness(void); // 10-100 (jamais d'écran noir)
void settings_set_volume(int percent);
void settings_set_brightness(int percent);

// Heure automatique par Internet (SNTP), activée par défaut.
bool settings_time_auto(void);
void settings_set_time_auto(bool enabled);

// Identifiants Wi-Fi : NVS en priorité, sinon valeurs de compilation
// (menuconfig). Renvoie false si aucun SSID n'est connu.
bool settings_wifi_get(char *ssid, size_t ssid_size, char *pass, size_t pass_size);
esp_err_t settings_wifi_set(const char *ssid, const char *pass);
