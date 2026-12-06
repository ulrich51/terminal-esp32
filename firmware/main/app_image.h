#pragma once

// IMAGE GENERATOR : saisie d'une description, génération sur le GPU d'AI-Tower
// via Mission Control, puis affichage du résultat plein écran.
// Appelé sous bsp_display_lock() ou depuis LVGL.
void app_image_open(void);
