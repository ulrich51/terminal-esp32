#pragma once

#include "lvgl.h"
#include "mc_client.h"

// Construit l'application Mission Control dans la page fournie. À appeler
// une fois, sous bsp_display_lock().
// on_rescan est appelé depuis la tâche LVGL au tap sur le bouton rescan :
// il doit seulement signaler la demande, jamais faire de réseau.
void mc_ui_build(lv_obj_t *page, void (*on_rescan)(void), void (*on_weather)(void));

// Met à jour les widgets avec les dernières données reçues. Thread-safe
// via bsp_display_lock côté appelant (mc_ui.c ne verrouille pas lui-même).
void mc_ui_update(const mc_summary_t *summary);

// Affiche un état d'erreur (Wi-Fi coupé, login échoué, etc.) à la place
// du contenu normal — jamais d'écran figé silencieusement.
void mc_ui_show_error(const char *message);

// Message d'information (rescan, mise à jour) dans le bandeau de statut.
void mc_ui_show_notice(const char *message);
