#pragma once

#include <stddef.h>
#include <stdint.h>

// IMA ADPCM 4 bits (quartet de poids faible d'abord), état continu : divise par
// quatre l'audio échangé avec le relais. Même algorithme que la classe Adpcm de
// server/kiosk_coach.py (Mission Control).
typedef struct {
    int value;
    int index;
} mc_adpcm_t;

// count pair ; écrit count / 2 octets dans out.
void mc_adpcm_encode(mc_adpcm_t *state, const int16_t *pcm, size_t count, uint8_t *out);

// Décode un octet en deux échantillons.
void mc_adpcm_decode(mc_adpcm_t *state, uint8_t byte, int16_t out[2]);
