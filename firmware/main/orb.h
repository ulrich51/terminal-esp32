#pragma once

#include <stdbool.h>
#include <stdint.h>

// L'orbe blanc de Mission Control (shared/avatar-widget/avatar.js, modèle
// « orb ») redessiné en C dans un tampon RGB565. Aucune dépendance à LVGL ni à
// ESP-IDF : le même fichier se compile sur le Mac pour prévisualiser.

#define ORB_SIZE 408     // côté de l'image carrée, en pixels
#define ORB_RADIUS 150.0f
#define ORB_PARTS 3      // œil gauche, œil droit, bouche

typedef enum {
    ORB_NEUTRAL, ORB_LISTENING, ORB_THINKING,
    ORB_HAPPY, ORB_DELIGHTED, ORB_CURIOUS, ORB_SORRY, ORB_SAD,
} orb_mood_t;

typedef struct { int x1, y1, x2, y2; } orb_rect_t; // bornes incluses, vide si x1 > x2

typedef enum { ORB_PRESS, ORB_DRAG, ORB_RELEASE, ORB_CANCEL } orb_touch_t;

// Réactions au doigt, reprises du modèle web.
typedef enum { ORB_GAG_NONE, ORB_GAG_TICKLE, ORB_GAG_STARTLE, ORB_GAG_DIZZY } orb_gag_t;

typedef struct {
    float h, hl, hr, rot, arc, gx, gy, az, sink, halo;
} orb_face_t;

typedef struct {
    uint16_t *frame; // image affichée, ORB_SIZE x ORB_SIZE
    uint16_t *base;  // boule et halo sans le visage
    uint8_t *falloff; // intensité du halo pour chaque pixel
    uint32_t rng;
    // Animation.
    float time, idle;
    orb_face_t face;
    float gaze_x, gaze_y, look_x, look_y, look_left;
    float blink, blink_in, mouth, hear, sleep, wink_at, arc_l, arc_r;
    int wink_side;
    orb_mood_t mood;
    // Doigt et réactions.
    orb_gag_t gag;
    float gag_at, startle_at;
    bool pressed, tap;                  // appui en cours, encore un simple toucher
    float finger_x, finger_y;           // position du doigt, repère de l'image
    float press_x, press_y;
    float sample_x, sample_y;           // dernier point retenu pour les gestes
    uint32_t sample_ms, swept_ms;
    float swept;                        // angle parcouru autour de la boule
    float follow_x, follow_y, follow_left;
    float near, cross, cross_left;      // doigt posé entre les yeux : il louche
    float face_x, face_y;               // centre du visage à l'écran
    // Dernière image dessinée.
    int lift;                           // saut de toute la boule (≤ 0), à appliquer par l'appelant
    bool gag_drawn;
    int halo_key;
    float pose[13];
    bool started;
    orb_rect_t drawn[ORB_PARTS];
} orb_t;

// Les trois tampons (ORB_SIZE² éléments chacun) sont fournis par l'appelant.
// Dessine la boule au repos dans frame.
void orb_init(orb_t *orb, uint16_t *frame, uint16_t *base, uint8_t *falloff, uint32_t seed);

// Avance l'animation de dt secondes et redessine frame. amp (0..1) : volume de
// la voix jouée ou entendue. Retourne le nombre de zones modifiées, écrites
// dans dirty (0 : image inchangée).
int orb_frame(orb_t *orb, float dt, orb_mood_t mood, bool talking, float amp,
              orb_rect_t dirty[ORB_PARTS]);

// Doigt posé, déplacé ou levé en (x, y), dans le repère de l'image sans son
// saut ; ms : horloge en millisecondes. Retourne true sur ORB_RELEASE si
// c'était un simple toucher (et non un geste) : à l'appelant d'agir.
bool orb_touch(orb_t *orb, orb_touch_t phase, float x, float y, uint32_t ms);

// Humeur d'une réplique (anglais), mêmes mots-clés que l'avatar web.
orb_mood_t orb_emotion(const char *text);
