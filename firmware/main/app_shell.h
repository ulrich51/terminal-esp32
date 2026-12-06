#pragma once

#include <stdint.h>
#include "lvgl.h"

// Interface façon smartphone : barre d'état, grilles de tuiles (4 par
// écran, défilement horizontal) et pile de pages avec retour.
// Toutes les fonctions s'appellent sous bsp_display_lock() ou depuis LVGL.

typedef struct {
    const char *icon;             // LV_SYMBOL_*, ignoré si image est fournie
    const lv_image_dsc_t *image;  // logo au centre des anneaux, ou NULL
    const char *title;            // en majuscules, comme sur Mission Control
    lv_event_cb_t open;
} shell_tile_t;

// Construit la barre d'état et la zone des applications.
void shell_init(void);
// Zone de contenu : parent des pages persistantes.
lv_obj_t *shell_content(void);
// Grille de tuiles paginée, 2 x 2 par écran.
void shell_tiles(lv_obj_t *parent, const shell_tile_t *tiles, int count);
// Ouvre une page temporaire (colonne), détruite au retour.
lv_obj_t *shell_open(const char *title);
// Affiche une page persistante (enfant de shell_content), masquée au retour.
void shell_show(lv_obj_t *page, const char *title);
// Minuterie liée à la vie d'une page ; cb est aussi appelé immédiatement.
void shell_page_timer(lv_obj_t *page, lv_timer_cb_t cb, uint32_t period_ms);
// Ferme toutes les pages ouvertes et revient à l'accueil.
void shell_go_home(void);
// Actions des zones tactiles de l'en-tête.
void shell_set_header_actions(lv_event_cb_t weather, lv_event_cb_t settings,
                              lv_event_cb_t network, lv_event_cb_t clock);
// Météo courante dans l'en-tête.
void shell_set_weather(const lv_image_dsc_t *icon, const char *text);
