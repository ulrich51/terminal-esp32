#pragma once

// WORLDWIDE NEWS : titres d'actualité par ville ; LLMFIT : modèles de langage
// adaptés au matériel d'AI-Tower. Les deux lisent Mission Control (kiosk_info.py).
// Appelés sous bsp_display_lock() ou depuis LVGL.
void app_news_open(void);
void app_llmfit_open(void);
void app_aisystem_open(void); // eGPU, RAM, disque, réseau et état d'AI-Tower
