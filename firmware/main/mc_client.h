#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define MC_MAX_PINNED 12
#define MC_NAME_LEN 48
#define MC_CATEGORY_LEN 24
#define MC_DESC_LEN 256
#define MC_COMMIT_LEN 128

typedef struct {
    char name[MC_NAME_LEN];
    char category[MC_CATEGORY_LEN];
    char status[12]; // "ACTIF" | "RALENTI" | "DORMANT"
    // Champs affichés dans la vue détail (tap sur la tuile).
    char description[MC_DESC_LEN];
    char last_commit_date[12];
    char last_commit_message[MC_COMMIT_LEN];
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

#define MC_HOURS 24

typedef struct {
    char hour[14]; // "YYYY-MM-DDTHH", heure locale du lieu
    bool has_temp;
    int temp;
    int precipitation; // probabilité en %, 0 si inconnue
    char icon[16];
} mc_hour_t;

typedef struct {
    bool stale; // le serveur n'a pas pu actualiser
    char city[48];
    char country[48];
    bool has_temp;
    int temp;
    char icon[16];
    int hour_count;
    mc_hour_t hours[MC_HOURS];
} mc_weather_t;

// GET /api/weather (prévision horaire du dashboard). Tâche de polling seulement.
esp_err_t mc_fetch_weather(mc_weather_t *out);

// POST /api/login avec le mot de passe Kconfig, conserve le cookie de
// session en mémoire pour les requêtes suivantes. À refaire si une requête
// renvoie 401 (session expirée après 30 jours, ou secret serveur changé).
esp_err_t mc_login(void);

// GET /api/kiosk/summary, parse le JSON compact dans out. Relance mc_login
// automatiquement une fois en cas de 401 avant d'abandonner.
esp_err_t mc_fetch_summary(mc_summary_t *out);

// POST /api/rescan puis attend la fin du scan (borné à ~60 s). À appeler
// depuis la tâche de polling uniquement : le client HTTP n'est pas réentrant.
esp_err_t mc_rescan(void);

// Cookie de session courant ("mc_auth=...") ou chaîne vide.
const char *mc_session_cookie(void);
