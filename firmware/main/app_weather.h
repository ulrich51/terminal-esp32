#pragma once

#include "lvgl.h"
#include "mc_client.h"

// Prévision météo, présentée comme le popover de Mission Control.
// À appeler sous bsp_display_lock() ou depuis LVGL.
void app_weather_update(const mc_weather_t *weather);
void app_weather_open(void);
// Emoji du dashboard pour une clé d'icône serveur ; size : 24, 40 ou 96.
const lv_image_dsc_t *app_weather_icon(const char *key, int size);
