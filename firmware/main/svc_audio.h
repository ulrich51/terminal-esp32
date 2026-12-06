#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

typedef enum {
    AUDIO_IDLE,
    AUDIO_RECORDING,
    AUDIO_PLAYING,
    AUDIO_MUSIC,
    AUDIO_VOICE, // conversation (English Coach)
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

// Conversation vocale, en PCM 16 bits mono. Appels bloquants, à faire depuis
// une tâche dédiée ; ctl est modifié par une autre tâche pour interrompre.
#define SVC_VOICE_RATE 16000

typedef enum {
    VOICE_GO,
    VOICE_FINISH, // enregistrement : envoyer maintenant
    VOICE_ABORT,
} voice_ctl_t;

// Écoute en direct : chaque bloc est remis à l'appelant au fil de l'eau (mono,
// composante continue retirée, niveau remonté). block, pause et hint sont
// appelés entre deux lectures du micro et ne doivent pas bloquer.
typedef struct {
    void (*block)(void *ctx, const int16_t *mono, size_t frames);
    void (*pause)(void *ctx, bool paused); // court silence, puis reprise éventuelle
    char (*hint)(void *ctx);               // 'G' : finir maintenant, 'W' : patienter, 0
    void *ctx;
} voice_sink_t;

// Écoute jusqu'au silence qui suit la parole (15 s au plus). Retourne 1 si la
// phrase est à envoyer, 0 si personne n'a parlé ou en cas d'abandon, -1 si le
// micro échoue.
int svc_audio_voice_listen(const voice_sink_t *sink, const volatile voice_ctl_t *ctl);

// Remplit au plus frames échantillons. Retourne leur nombre, 0 si la suite
// n'est pas encore là (silence), -1 à la fin.
typedef int (*voice_source_t)(void *ctx, int16_t *mono, size_t frames);

// Joue la source jusqu'à sa fin ; false si le haut-parleur échoue.
bool svc_audio_voice_stream(voice_source_t source, void *ctx, const volatile voice_ctl_t *ctl);

// Niveau sonore instantané de la conversation, de 0 à 100.
int svc_audio_level(void);
