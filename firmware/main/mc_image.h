#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Client du générateur d'images de Mission Control. Tampons propres : il ne
// partage rien avec mc_client.c et peut tourner pendant que le polling travaille.

#define MC_IMAGE_JOB_LEN 48
#define MC_IMAGE_MSG_LEN 96

typedef enum {
    MC_IMAGE_PENDING,   // en file d'attente ou en cours
    MC_IMAGE_DONE,
    MC_IMAGE_FAILED,
    MC_IMAGE_CANCELLED,
} mc_image_state_t;

#define MC_IMAGE_CHOICES 24
#define MC_IMAGE_ID_LEN 32

// Liste de choix (styles ou modèles) du générateur.
typedef struct {
    int count;
    char id[MC_IMAGE_CHOICES][MC_IMAGE_ID_LEN];
    char names[MC_IMAGE_CHOICES * 40]; // libellés séparés par '\n', sans accents
} mc_image_list_t;

esp_err_t mc_image_styles(mc_image_list_t *list);
esp_err_t mc_image_models(mc_image_list_t *list);

// Lance une génération carrée ; job reçoit l'identifiant. style et model
// peuvent être vides (valeurs par défaut du serveur).
esp_err_t mc_image_generate(const char *prompt, const char *style, const char *model, char job[MC_IMAGE_JOB_LEN], char msg[MC_IMAGE_MSG_LEN]);
// Interroge l'avancement ; msg reçoit le texte à afficher.
esp_err_t mc_image_status(const char *job, mc_image_state_t *state, char msg[MC_IMAGE_MSG_LEN]);
esp_err_t mc_image_cancel(const char *job);
// Identifiant de la plus récente image de la galerie.
esp_err_t mc_image_latest(char id[MC_IMAGE_JOB_LEN]);
// Télécharge le JPEG (alloué en PSRAM, à libérer avec heap_caps_free).
// gallery : true si ref est un identifiant de galerie, false pour un job.
esp_err_t mc_image_fetch(const char *ref, bool gallery, uint8_t **jpeg, size_t *len);

// Envoie la voix (PCM 16 bits mono 16 kHz) à Mission Control, qui la transcrit en
// français ; text reçoit la phrase (vide si rien n'a été compris).
esp_err_t mc_image_transcribe(const int16_t *pcm, size_t samples, char *text, size_t size);
