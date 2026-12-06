#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "svc_audio.h"

// Client de POST /api/kiosk/coach/stream (Mission Control, qui relaie vers
// English Coach) : voir server/kiosk_coach.py pour le format. La voix de
// l'élève monte pendant qu'il parle et la réponse se joue dès sa première
// phrase.

#define MC_COACH_HISTORY 8
#define MC_COACH_TEXT 401

typedef struct {
    bool user;
    char text[MC_COACH_TEXT];
} mc_coach_msg_t;

typedef struct {
    mc_coach_msg_t msg[MC_COACH_HISTORY];
    int count;
} mc_coach_history_t;

typedef enum { MC_COACH_LISTENING, MC_COACH_THINKING, MC_COACH_SPEAKING } mc_coach_phase_t;

typedef struct {
    const char *topic;
    bool listen;                 // false : le coach ouvre la conversation
    volatile voice_ctl_t *ctl;   // interruption au doigt (écoute et lecture)
    const volatile bool *closed; // conversation quittée
    void (*phase)(void *ctx, mc_coach_phase_t phase);
    void (*sentence)(void *ctx, const char *text); // chaque phrase reçue
    void *ctx;
} mc_coach_io_t;

// Un tour de conversation, bloquant : écoute (si demandé), envoi, lecture de la
// réponse. *spoke vaut false si personne n'a parlé ou si rien n'a été compris.
// L'historique est complété. En cas d'échec, *error décrit le problème.
esp_err_t mc_coach_turn(const mc_coach_io_t *io, mc_coach_history_t *history,
                        bool *spoke, const char **error);

// Réveille le modèle en tâche de fond, sans attendre.
void mc_coach_warm(void);
