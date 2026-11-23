#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define MC_MAX_PINNED 12
#define MC_NAME_LEN 48
#define MC_CATEGORY_LEN 24

typedef struct {
    char name[MC_NAME_LEN];
    char category[MC_CATEGORY_LEN];
    char status[12]; // "ACTIF" | "RALENTI" | "DORMANT"
} mc_pinned_tile_t;

typedef struct {
    int project_count;
    int status_actif;
    int status_ralenti;
    int status_dormant;
    int github_radar_watching;
    int pinned_count;
    mc_pinned_tile_t pinned[MC_MAX_PINNED];
    char generated_at[24];

    // Widget météo, optionnel (dépend du catalogue activé côté serveur
    // dans TERMINAL ESP32 — voir "widgets" dans /api/kiosk/summary).
    bool widget_weather_present;
    char widget_weather_city[32];
    int widget_weather_temp;
    char widget_weather_icon[16]; // "sun" | "sun-cloud" | "cloud" | "rain-light" | "rain-heavy"
} mc_summary_t;

// Initialise Wi-Fi (STA) à partir de Kconfig et bloque jusqu'à connexion
// ou échec définitif. Appelé une fois depuis app_main avant toute requête.
esp_err_t mc_wifi_start(void);

// POST /api/login avec le mot de passe Kconfig, conserve le cookie de
// session en mémoire pour les requêtes suivantes. À refaire si une requête
// renvoie 401 (session expirée après 30 jours, ou secret serveur changé).
esp_err_t mc_login(void);

// GET /api/kiosk/summary, parse le JSON compact dans out. Relance mc_login
// automatiquement une fois en cas de 401 avant d'abandonner.
esp_err_t mc_fetch_summary(mc_summary_t *out);
