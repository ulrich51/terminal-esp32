#pragma once

#include "lvgl.h"

// Pages des réglages, ouvertes depuis leur tuile.
void settings_wifi_open(lv_event_t *e);
void settings_audio_open(lv_event_t *e);
void settings_display_open(lv_event_t *e);
void settings_power_open(lv_event_t *e);
void settings_about_open(lv_event_t *e);
void settings_sleep_open(lv_event_t *e); // veille profonde, reveil par BOOT ou RESET
