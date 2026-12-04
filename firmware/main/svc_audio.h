#pragma once

#include "esp_err.h"

typedef enum {
    AUDIO_IDLE,
    AUDIO_RECORDING,
    AUDIO_PLAYING,
    AUDIO_MUSIC,
    AUDIO_ERROR,
} audio_state_t;

// Codecs du BSP : ES8311 (haut-parleur) et ES7210 (micros 1 et 2).
// L'annulation d'écho n'est pas implémentée.
//
// Le volume des réglages (settings_volume) s'applique à la lecture et au
// gain d'enregistrement ; tout futur usage audio doit passer par ce module.
audio_state_t svc_audio_state(void);

// Crête du dernier enregistrement, en % de la pleine échelle.
int svc_audio_last_peak(void);

// Amplification appliquée à la dernière réécoute, en dixièmes (25 = x2,5).
int svc_audio_playback_gain_x10(void);

// Enregistre quelques secondes puis les rejoue, amplifiées (tâche de fond).
void svc_audio_mic_test(void);

// Joue une mélodie de test, ou l'arrête si elle est en cours.
void svc_audio_music_toggle(void);

// Change le volume de la lecture en cours (sans l'enregistrer).
void svc_audio_set_volume(int percent);

// Interrompt le test en cours.
void svc_audio_stop(void);
