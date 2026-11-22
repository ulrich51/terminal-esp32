#pragma once

#include "mc_client.h"

// Construit l'écran kiosk sur l'écran LVGL actif. À appeler une fois après
// bsp_display_start(), sous bsp_display_lock().
void mc_ui_build(void);

// Met à jour les widgets avec les dernières données reçues. Thread-safe
// via bsp_display_lock côté appelant (mc_ui.c ne verrouille pas lui-même).
void mc_ui_update(const mc_summary_t *summary);

// Affiche un état d'erreur (Wi-Fi coupé, login échoué, etc.) à la place
// du contenu normal — jamais d'écran figé silencieusement.
void mc_ui_show_error(const char *message);
