#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <string.h>
#include "orb.h"

#define PI_F 3.14159265f
#define CENTER ((ORB_SIZE - 1) * 0.5f)
#define HALO_OUTER (1.35f * ORB_RADIUS)
#define SLEEP_AFTER_S 60.0f

// Géométrie du visage, en radians sur la sphère.
#define EYE_A 0.115f   // demi-largeur
#define EYE_B 0.25f    // demi-hauteur
#define EYE_LON 0.27f  // écart à l'axe du visage
#define EYE_LAT (-0.02f)
#define MOUTH_LAT 0.52f
#define ARC_POINTS 7
#define CELL 8 // pas de la grille de projection inverse, en pixels
#define EDGE (1.0f / ORB_RADIUS) // un pixel, en unités de sphère

// Toucher (distances en pixels).
#define TAP_SLOP 20.0f         // au-delà, ce n'est plus un simple toucher
#define BALL_REACH (1.05f * ORB_RADIUS)
#define CROSS_REACH 69.0f      // autour du point entre les yeux
#define DASH_SPEED 1000.0f     // px/s vers la boule : elle sursaute
#define DIZZY_ANGLE 8.5f       // radians parcourus autour d'elle
#define TICKLE_S 1.7f
#define STARTLE_S 0.9f
#define DIZZY_S 2.8f

// Réactions : yeux « > < » et spirale.
#define CHEVRON (1.3f * EYE_A)
#define CHEVRON_WIDTH (0.075f * 0.5f)
#define SPIRAL_RADIUS (1.5f * EYE_A)
#define SPIRAL_TURNS 2.6f
#define SPIRAL_WIDTH (0.035f * 0.5f)

typedef struct { float r, g, b; } rgb_t;

static const rgb_t BACKGROUND = { 5, 7, 10 }; // COLOR_BG
static const rgb_t EYE = { 16, 18, 22 };
static const rgb_t GLINT = { 255, 255, 255 };
static const rgb_t HALO_BLUE = { 120, 190, 255 };
static const rgb_t HALO_GREEN = { 74, 222, 128 }; // COLOR_ACTIF : « je t'écoute »

static const uint8_t BAYER[16] = { 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

// Le FPU de l'ESP32-S3 n'a pas de racine carrée : approximation par inverse
// (deux itérations de Newton), bien assez précise pour des pixels.
static inline float fsqrt(float x)
{
    if (x <= 0) return 0;
    union { float f; uint32_t i; } u = { x };
    u.i = 0x5f375a86 - (u.i >> 1);
    float half = 0.5f * x;
    u.f *= 1.5f - half * u.f * u.f;
    u.f *= 1.5f - half * u.f * u.f;
    return x * u.f;
}

static inline int ifloor(float v) // v > -1024
{
    return (int)(v + 1024.0f) - 1024;
}

static float cube(float v)
{
    return v * v * v;
}

static float mixf(float a, float b, float t)
{
    return a + (b - a) * t;
}

static rgb_t mix(rgb_t a, rgb_t b, float t)
{
    return (rgb_t){ mixf(a.r, b.r, t), mixf(a.g, b.g, t), mixf(a.b, b.b, t) };
}

// Tramage ordonné relatif au fond : la couleur de fond reste exactement celle
// de la page, les dégradés clairs ne font pas de bandes en 16 bits.
static uint16_t pack(rgb_t c, int x, int y)
{
    float t = (BAYER[(y & 3) * 4 + (x & 3)] + 0.5f) / 16.0f;
    int r = ((int)BACKGROUND.r >> 3) + ifloor((c.r - BACKGROUND.r) * 0.125f + t);
    int g = ((int)BACKGROUND.g >> 2) + ifloor((c.g - BACKGROUND.g) * 0.25f + t);
    int b = ((int)BACKGROUND.b >> 3) + ifloor((c.b - BACKGROUND.b) * 0.125f + t);
    r = r < 0 ? 0 : r > 31 ? 31 : r;
    g = g < 0 ? 0 : g > 63 ? 63 : g;
    b = b < 0 ? 0 : b > 31 ? 31 : b;
    return (uint16_t)(r << 11 | g << 5 | b);
}

static rgb_t unpack(uint16_t p)
{
    int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    return (rgb_t){ (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2) };
}

// Boule blanche éclairée en haut à gauche : même dégradé à deux cercles que le
// canvas d'origine, puis un liseré gris sur le bord.
static rgb_t ball_color(float x, float y)
{
    const float R = ORB_RADIUS;
    const float x0 = -0.35f * R, y0 = -0.4f * R, r0 = 0.08f * R;
    const float dx = 0.25f * R, dy = 0.3f * R, dr = 1.17f * R;
    float px = x - x0, py = y - y0;
    float a = dx * dx + dy * dy - dr * dr;
    float b = -2 * (px * dx + py * dy + r0 * dr);
    float c = px * px + py * py - r0 * r0;
    float t = (-b - fsqrt(fmaxf(b * b - 4 * a * c, 0))) / (2 * a);
    t = clampf(t, 0, 1);
    const rgb_t white = { 255, 255, 255 }, soft = { 244, 246, 249 }, edge = { 191, 198, 210 };
    rgb_t color = t < 0.55f ? mix(white, soft, t / 0.55f) : mix(soft, edge, (t - 0.55f) / 0.45f);
    float rim = clampf((fsqrt(x * x + y * y) - 0.8f * R) / (0.2f * R), 0, 1);
    return mix(color, (rgb_t){ 150, 160, 180 }, 0.35f * rim);
}

static void paint_span(orb_t *orb, int y, int x1, int x2, rgb_t color, float alpha,
                       const uint16_t lut[256][16])
{
    float fy = y - CENTER;
    if (x1 < 0) x1 = 0;
    if (x2 > ORB_SIZE - 1) x2 = ORB_SIZE - 1;
    for (int x = x1; x <= x2; x++) {
        float fx = x - CENTER;
        float d2 = fx * fx + fy * fy;
        if (d2 < (ORB_RADIUS - 1) * (ORB_RADIUS - 1)) continue; // intérieur : inchangé
        int i = y * ORB_SIZE + x;
        uint16_t p = lut[orb->falloff[i]][(y & 3) * 4 + (x & 3)];
        if (d2 < (ORB_RADIUS + 1) * (ORB_RADIUS + 1)) {
            float cover = clampf(ORB_RADIUS + 0.5f - fsqrt(d2), 0, 1);
            rgb_t around = mix(BACKGROUND, color, alpha * orb->falloff[i] / 255.0f);
            p = pack(mix(around, ball_color(fx, fy), cover), x, y);
        }
        orb->base[i] = orb->frame[i] = p;
    }
}

// Réécrit tout ce qui entoure la boule (halo et bord lissé) dans base et frame.
static void paint_halo(orb_t *orb, rgb_t color, float alpha)
{
    static uint16_t lut[256][16]; // trop gros pour la pile de la tâche LVGL
    for (int v = 0; v < 256; v++) {
        rgb_t c = mix(BACKGROUND, color, alpha * v / 255.0f);
        for (int i = 0; i < 16; i++) lut[v][i] = pack(c, i & 3, i >> 2);
    }
    const float inner = ORB_RADIUS - 2;
    for (int y = 0; y < ORB_SIZE; y++) {
        float fy = y - CENTER;
        if (fabsf(fy) >= HALO_OUTER) continue;
        float out = fsqrt(HALO_OUTER * HALO_OUTER - fy * fy) + 1;
        if (fabsf(fy) < inner) {
            float in = fsqrt(inner * inner - fy * fy);
            paint_span(orb, y, (int)(CENTER - out), (int)(CENTER - in) + 1, color, alpha, lut);
            paint_span(orb, y, (int)(CENTER + in), (int)(CENTER + out) + 1, color, alpha, lut);
        } else {
            paint_span(orb, y, (int)(CENTER - out), (int)(CENTER + out) + 1, color, alpha, lut);
        }
    }
}

static float random01(orb_t *orb)
{
    uint32_t x = orb->rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    orb->rng = x;
    return (x >> 8) / 16777216.0f;
}

void orb_init(orb_t *orb, uint16_t *frame, uint16_t *base, uint8_t *falloff, uint32_t seed)
{
    memset(orb, 0, sizeof(*orb));
    orb->frame = frame;
    orb->base = base;
    orb->falloff = falloff;
    orb->rng = seed ? seed : 1;
    orb->face = (orb_face_t){ .h = 1, .hl = 1, .hr = 1 };
    orb->blink_in = 2.5f;
    orb->wink_at = -10;
    orb->startle_at = -10;
    orb->face_x = orb->face_y = CENTER;
    orb->halo_key = -1;
    for (int p = 0; p < ORB_PARTS; p++) orb->drawn[p] = (orb_rect_t){ 1, 1, 0, 0 };
    for (int y = 0; y < ORB_SIZE; y++) {
        for (int x = 0; x < ORB_SIZE; x++) {
            float fx = x - CENTER, fy = y - CENTER;
            float d2 = fx * fx + fy * fy;
            int i = y * ORB_SIZE + x;
            falloff[i] = 0;
            if (d2 >= HALO_OUTER * HALO_OUTER) { // coins : fond, jamais repeints ensuite
                base[i] = frame[i] = pack(BACKGROUND, x, y);
                continue;
            }
            float d = fsqrt(d2);
            falloff[i] = (uint8_t)(255 * clampf((HALO_OUTER - d) / (HALO_OUTER - 0.95f * ORB_RADIUS), 0, 1));
            if (d < ORB_RADIUS) base[i] = frame[i] = pack(ball_color(fx, fy), x, y);
        }
    }
    paint_halo(orb, HALO_BLUE, 0);
    orb->halo_key = 0;
}

static orb_face_t preset(orb_mood_t mood)
{
    orb_face_t f = { .h = 1, .hl = 1, .hr = 1 };
    switch (mood) {
    case ORB_LISTENING: f.h = 1.12f; f.gy = -0.15f; f.az = 0.05f; f.halo = 1; break;
    case ORB_THINKING: f.h = 0.9f; f.gx = -0.7f; f.gy = -0.8f; f.az = 0.16f; f.halo = 0.5f; break;
    case ORB_HAPPY: f.arc = 1; f.h = 0.9f; f.az = -0.04f; break;
    case ORB_DELIGHTED: f.arc = 1; f.h = 1.05f; f.az = -0.08f; f.halo = 0.8f; break;
    case ORB_CURIOUS: f.hl = 1.25f; f.hr = 0.8f; f.az = 0.1f; f.gy = -0.1f; break;
    case ORB_SORRY: f.h = 0.85f; f.rot = -0.28f; f.gy = 0.3f; f.sink = 0.03f; break;
    case ORB_SAD: f.h = 0.72f; f.rot = -0.38f; f.gy = 0.5f; f.sink = 0.07f; f.az = 0.04f; break;
    default: break;
    }
    return f;
}

static void ease(float *value, float target, float k)
{
    *value += (target - *value) * k;
}

static void start_gag(orb_t *orb, orb_gag_t gag)
{
    orb->gag = gag;
    orb->gag_at = orb->time;
}

static float gag_length(orb_gag_t gag)
{
    return gag == ORB_GAG_TICKLE ? TICKLE_S : gag == ORB_GAG_STARTLE ? STARTLE_S : DIZZY_S;
}

static float gag_progress(const orb_t *orb)
{
    return clampf((orb->time - orb->gag_at) / gag_length(orb->gag), 0, 1);
}

// Fondu d'entrée et de sortie d'une réaction.
static float gag_envelope(const orb_t *orb)
{
    if (!orb->gag) return 0;
    float u = gag_progress(orb);
    return clampf(fminf(u / 0.12f, (1 - u) / 0.15f), 0, 1);
}

// Gestes pendant le glissement : tourner autour de la boule, foncer dessus.
static void gesture(orb_t *orb, float x, float y, uint32_t ms)
{
    uint32_t elapsed = ms - orb->sample_ms;
    if (elapsed < 30) return; // assez d'écart pour mesurer une vitesse
    float dx = x - CENTER, dy = y - CENTER, px = orb->sample_x - CENTER, py = orb->sample_y - CENTER;
    float dist = fsqrt(dx * dx + dy * dy), before = fsqrt(px * px + py * py);
    if (elapsed < 300) {
        if (dist > 0.6f * ORB_RADIUS && dist < 3.5f * ORB_RADIUS) {
            float da = atan2f(px * dy - py * dx, px * dx + py * dy);
            if (ms - orb->swept_ms > 3500) orb->swept = 0, orb->swept_ms = ms;
            orb->swept += da;
            if (fabsf(orb->swept) > DIZZY_ANGLE && !orb->gag) {
                start_gag(orb, ORB_GAG_DIZZY);
                orb->swept = 0;
            }
        } else {
            orb->swept = 0;
        }
        float mx = x - orb->sample_x, my = y - orb->sample_y;
        float speed = fsqrt(mx * mx + my * my) * 1000 / elapsed;
        if (speed > DASH_SPEED && dist < before - 8 && dist < 2.4f * ORB_RADIUS &&
            orb->time - orb->startle_at > 5 && !orb->gag) {
            start_gag(orb, ORB_GAG_STARTLE);
            orb->startle_at = orb->time;
        }
    }
    orb->sample_x = x;
    orb->sample_y = y;
    orb->sample_ms = ms;
}

bool orb_touch(orb_t *orb, orb_touch_t phase, float x, float y, uint32_t ms)
{
    if (phase == ORB_CANCEL || (phase != ORB_PRESS && !orb->pressed)) {
        orb->pressed = orb->tap = false;
        return false;
    }
    orb->idle = 0;
    orb->finger_x = x;
    orb->finger_y = y;
    // Le regard suit le doigt, encore un moment après.
    orb->follow_x = clampf((x - CENTER) / 240, -1, 1);
    orb->follow_y = clampf((y - CENTER) / 170, -1, 1);
    orb->follow_left = 2.5f;

    if (phase == ORB_PRESS) {
        orb->pressed = orb->tap = true;
        orb->press_x = orb->sample_x = x;
        orb->press_y = orb->sample_y = y;
        orb->sample_ms = orb->swept_ms = ms;
        orb->swept = orb->near = 0;
        if (orb->sleep > 0.4f && !orb->gag) { // réveil en sursaut
            start_gag(orb, ORB_GAG_STARTLE);
            orb->sleep = 0.39f; // ne pas sursauter deux fois
        }
        return false;
    }

    float dx = x - orb->press_x, dy = y - orb->press_y;
    if (dx * dx + dy * dy > TAP_SLOP * TAP_SLOP) orb->tap = false;
    if (phase == ORB_DRAG) {
        gesture(orb, x, y, ms);
        return false;
    }

    bool tap = orb->tap;
    orb->pressed = orb->tap = false;
    float bx = orb->press_x - CENTER, by = orb->press_y - CENTER;
    if (tap && bx * bx + by * by < BALL_REACH * BALL_REACH && orb->gag != ORB_GAG_STARTLE)
        start_gag(orb, ORB_GAG_TICKLE);
    return tap;
}

static void animate(orb_t *orb, float dt, orb_mood_t mood, bool talking, float amp)
{
    orb->time += dt;
    orb_face_t t = preset(mood);
    float k = fminf(1, dt * 7);
    orb_face_t *f = &orb->face;
    ease(&f->h, t.h, k);
    ease(&f->hl, t.hl, k);
    ease(&f->hr, t.hr, k);
    ease(&f->rot, t.rot, k);
    ease(&f->arc, t.arc, k);
    ease(&f->gx, t.gx, k);
    ease(&f->gy, t.gy, k);
    ease(&f->az, t.az, k);
    ease(&f->sink, t.sink, k);
    ease(&f->halo, t.halo, k);

    orb->blink_in -= dt;
    if (orb->blink_in <= 0) {
        orb->blink = 1;
        orb->blink_in = 2.2f + random01(orb) * 3.2f;
    }
    orb->blink = fmaxf(0, orb->blink - dt * 7);

    // Regard au repos : petits coups d'oeil, parfois franchement à côté.
    orb->look_left -= dt;
    if (orb->look_left <= 0) {
        if (random01(orb) < 0.4f) {
            orb->look_x = (random01(orb) < 0.5f ? -1 : 1) * (0.7f + random01(orb) * 0.3f);
            orb->look_y = (random01(orb) - 0.5f) * 0.3f;
            orb->look_left = 0.9f + random01(orb) * 1.1f;
        } else {
            orb->look_x = (random01(orb) - 0.5f) * 0.4f;
            orb->look_y = (random01(orb) - 0.5f) * 0.25f;
            orb->look_left = 1.2f + random01(orb) * 2.4f;
        }
    }

    if (mood != orb->mood) {
        orb->mood = mood;
        if (mood == ORB_HAPPY) {
            orb->wink_at = orb->time + 0.25f;
            orb->wink_side = random01(orb) < 0.5f ? -1 : 1;
        }
    }

    // Sommeil après une minute sans rien : yeux mi-clos, tête qui tombe.
    if (orb->gag && orb->time - orb->gag_at > gag_length(orb->gag)) orb->gag = ORB_GAG_NONE;
    orb->idle = mood == ORB_NEUTRAL && !talking && !orb->gag && !orb->pressed ? orb->idle + dt : 0;
    bool sleeping = orb->idle > SLEEP_AFTER_S;
    ease(&orb->sleep, sleeping, fminf(1, dt * (sleeping ? 1.2f : 6)));

    float since = orb->time - orb->wink_at;
    bool winking = since > 0 && since < 1;
    float ka = fminf(1, dt * 14);
    ease(&orb->arc_l, winking ? orb->wink_side < 0 : f->arc, ka);
    ease(&orb->arc_r, winking ? orb->wink_side > 0 : f->arc, ka);

    // Doigt posé une seconde entre les yeux : il louche, et un peu après qu'on
    // l'a levé, sinon le doigt cache tout.
    float nx = orb->finger_x - orb->face_x, ny = orb->finger_y - orb->face_y;
    bool near = orb->pressed && nx * nx + ny * ny < CROSS_REACH * CROSS_REACH;
    orb->near = near ? orb->near + dt : 0;
    if (orb->near > 1 && !orb->gag && orb->sleep < 0.3f) {
        orb->cross_left = 1.2f;
        orb->tap = false;
    } else {
        orb->cross_left = fmaxf(0, orb->cross_left - dt);
    }
    ease(&orb->cross, orb->cross_left > 0 && !orb->gag, fminf(1, dt * 9));

    orb->follow_left = orb->pressed ? 2.5f : fmaxf(0, orb->follow_left - dt);
    bool follow = orb->follow_left > 0;
    float tx = follow ? orb->follow_x : orb->look_x, ty = follow ? orb->follow_y : orb->look_y;
    float kg = fminf(1, dt * (follow ? 12 : 9));
    if (orb->gag == ORB_GAG_DIZZY) {
        float ge = gag_envelope(orb);
        tx = cosf(orb->time * 6) * 0.7f * ge;
        ty = sinf(orb->time * 6) * 0.5f * ge;
        kg = fminf(1, dt * 14);
    } else if (orb->sleep > 0.5f) {
        tx = 0, ty = 0.3f;
    }
    ease(&orb->gaze_x, tx, kg);
    ease(&orb->gaze_y, ty, kg);

    ease(&orb->mouth, talking ? clampf(amp, 0, 1) : 0, fminf(1, dt * 22));
    ease(&orb->hear, mood == ORB_LISTENING ? clampf(amp, 0, 1) : 0, fminf(1, dt * 12));
}

// Orientation du visage pour une image : la « tête » tourne, la boule reste.
typedef struct {
    float kx, ky, c, s; // rotation autour d'un axe dans le plan de l'écran
    float cz, sz;       // inclinaison du corps
    float cx, cy;       // centre du visage (affaissement, secousses)
} view_t;

static void forward(const view_t *v, float lon, float lat, float *px, float *py, float *depth)
{
    float x = cosf(lat) * sinf(lon), y = sinf(lat), z = cosf(lat) * cosf(lon);
    float kd = (v->kx * x + v->ky * y) * (1 - v->c);
    float rx = x * v->c + v->ky * z * v->s + v->kx * kd;
    float ry = y * v->c - v->kx * z * v->s + v->ky * kd;
    *depth = z * v->c + (v->kx * y - v->ky * x) * v->s;
    *px = v->cx + (rx * v->cz - ry * v->sz) * ORB_RADIUS;
    *py = v->cy + (rx * v->sz + ry * v->cz) * ORB_RADIUS;
}

// Pixel vers coordonnées du visage (≈ longitude, latitude près du centre).
static bool inverse(const view_t *v, float px, float py, float *u, float *w)
{
    float sx = (px - v->cx) / ORB_RADIUS, sy = (py - v->cy) / ORB_RADIUS;
    float x = sx * v->cz + sy * v->sz, y = -sx * v->sz + sy * v->cz;
    float z2 = 1 - x * x - y * y;
    if (z2 <= 0) return false;
    float z = fsqrt(z2), s = -v->s;
    float kd = (v->kx * x + v->ky * y) * (1 - v->c);
    float rz = z * v->c + (v->kx * y - v->ky * x) * s;
    if (rz < 0.05f) return false;
    *u = x * v->c + v->ky * z * s + v->kx * kd;
    *w = y * v->c - v->kx * z * s + v->ky * kd;
    return true;
}

// Ovale lissé : la racine n'est calculée que sur le pixel du bord.
typedef struct {
    float ia, ib, small; // 1/a, 1/b, plus petit rayon
    float in2, out2;     // seuils : plein en deçà, vide au-delà
} oval_t;

static oval_t make_oval(float a, float b)
{
    float small = fminf(a, b);
    float m = EDGE / small;
    float in = fmaxf(0, 1 - m);
    return (oval_t){ 1 / a, 1 / b, small, in * in, (1 + m) * (1 + m) };
}

static inline float oval_cover(const oval_t *o, float du, float dv)
{
    float x = du * o->ia, y = dv * o->ib;
    float n2 = x * x + y * y;
    if (n2 >= o->out2) return 0;
    if (n2 <= o->in2) return 1;
    return clampf(0.5f - (fsqrt(n2) - 1) * o->small * ORB_RADIUS, 0, 1);
}

typedef struct {
    float u, v;       // centre
    float cr, sr;     // rotation
    float a, b;       // demi-largeur, demi-hauteur
    float straight;   // moitié de la partie droite de la capsule
    oval_t body, shine;
    float alpha;      // capsule noire
    float glint;      // reflet
    float arc;        // œil rieur « ^ »
    float reach2;     // au-delà de cette distance du centre, rien à dessiner
    float arc_u[ARC_POINTS], arc_v[ARC_POINTS], arc_il[ARC_POINTS];
    // Dessin comique à la place de l'oeil.
    orb_gag_t glyph;
    float hide;                       // son opacité
    float tip_u, tip_v;               // « > < » : pointe
    float end_u[2], end_v[2], il[2];  // extrémités des deux branches, 1/longueur²
    float spin;                       // spirale : rotation
} eye_t;

#define ARC_WIDTH (0.15f * 0.85f * 0.5f) // demi-épaisseur du trait « ^ »

static void rect_add(orb_rect_t *r, int x1, int y1, int x2, int y2)
{
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > ORB_SIZE - 1) x2 = ORB_SIZE - 1;
    if (y2 > ORB_SIZE - 1) y2 = ORB_SIZE - 1;
    if (x1 > x2 || y1 > y2) return;
    if (r->x1 > r->x2) {
        *r = (orb_rect_t){ x1, y1, x2, y2 };
        return;
    }
    if (x1 < r->x1) r->x1 = x1;
    if (y1 < r->y1) r->y1 = y1;
    if (x2 > r->x2) r->x2 = x2;
    if (y2 > r->y2) r->y2 = y2;
}

// Rectangle écran contenant l'ovale (u, v, rayons) du visage.
static orb_rect_t bounds(const view_t *view, float u, float v, float ru, float rv)
{
    static const float ring[8][2] = { { 1, 0 }, { 0.707f, 0.707f }, { 0, 1 }, { -0.707f, 0.707f },
                                      { -1, 0 }, { -0.707f, -0.707f }, { 0, -1 }, { 0.707f, -0.707f } };
    orb_rect_t r = { 1, 1, 0, 0 };
    for (int i = 0; i < 8; i++) {
        float x, y, z;
        forward(view, u + ru * 1.12f * ring[i][0], v + rv * 1.12f * ring[i][1], &x, &y, &z);
        rect_add(&r, (int)x - 3, (int)y - 3, (int)x + 4, (int)y + 4);
    }
    return r;
}

static inline void blend(uint16_t *p, rgb_t color, uint16_t solid, float alpha)
{
    if (alpha <= 0.02f) return;
    if (alpha >= 0.98f) {
        *p = solid;
        return;
    }
    rgb_t c = mix(unpack(*p), color, alpha);
    int r = (int)(c.r + 4), g = (int)(c.g + 2), b = (int)(c.b + 4);
    *p = (uint16_t)((r > 255 ? 31 : r >> 3) << 11 | (g > 255 ? 63 : g >> 2) << 5 |
                    (b > 255 ? 31 : b >> 3));
}

#define SOLID(c) ((uint16_t)(((int)(c).r >> 3) << 11 | ((int)(c).g >> 2) << 5 | (int)(c).b >> 3))

typedef void (*shade_t)(uint16_t *pixel, float u, float v, const void *shape);

// Applique shade à chaque pixel visible du rectangle. La projection inverse
// n'est calculée qu'aux coins d'une grille, puis interpolée ; au bord de la
// boule, elle l'est pixel par pixel.
static inline __attribute__((always_inline)) void raster(orb_t *orb, const view_t *view, orb_rect_t r,
                                                         shade_t shade, const void *shape)
{
    for (int top = r.y1; top <= r.y2; top += CELL) {
        float lu = 0, lv = 0, bu = 0, bv = 0;
        bool left = inverse(view, r.x1, top, &lu, &lv);
        left = inverse(view, r.x1, top + CELL, &bu, &bv) && left;
        for (int x0 = r.x1; x0 <= r.x2; x0 += CELL) {
            float ru = 0, rv = 0, su = 0, sv = 0;
            bool right = inverse(view, x0 + CELL, top, &ru, &rv);
            right = inverse(view, x0 + CELL, top + CELL, &su, &sv) && right;
            int w = r.x2 - x0 + 1 < CELL ? r.x2 - x0 + 1 : CELL;
            int h = r.y2 - top + 1 < CELL ? r.y2 - top + 1 : CELL;
            for (int j = 0; j < h; j++) {
                uint16_t *row = &orb->frame[(top + j) * ORB_SIZE + x0];
                if (left && right) {
                    float t = j * (1.0f / CELL);
                    float u = mixf(lu, bu, t), v = mixf(lv, bv, t);
                    float du = (mixf(ru, su, t) - u) * (1.0f / CELL);
                    float dv = (mixf(rv, sv, t) - v) * (1.0f / CELL);
                    for (int i = 0; i < w; i++, u += du, v += dv) shade(&row[i], u, v, shape);
                } else {
                    for (int i = 0; i < w; i++) {
                        float u, v;
                        if (inverse(view, x0 + i, top + j, &u, &v)) shade(&row[i], u, v, shape);
                    }
                }
            }
            lu = ru, lv = rv, bu = su, bv = sv, left = right;
        }
    }
}

// atan2 approché (erreur < 0,01 rad), sans la bibliothèque flottante.
static inline float fast_angle(float y, float x)
{
    float ax = fabsf(x), ay = fabsf(y);
    float q = fminf(ax, ay) / fmaxf(fmaxf(ax, ay), 1e-6f);
    float a = q * (PI_F / 4 + 0.273f * (1 - q));
    if (ay > ax) a = PI_F / 2 - a;
    if (x < 0) a = PI_F - a;
    return y < 0 ? -a : a;
}

static float segment2(float px, float py, float ax, float ay, float bx, float by, float il)
{
    float dx = bx - ax, dy = by - ay;
    float h = clampf(((px - ax) * dx + (py - ay) * dy) * il, 0, 1);
    float ex = px - ax - dx * h, ey = py - ay - dy * h;
    return ex * ex + ey * ey;
}

// Distance² du point au dessin comique, centré sur l'oeil.
static inline float glyph2(const eye_t *e, float du, float dv)
{
    if (e->glyph == ORB_GAG_TICKLE) {
        return fminf(segment2(du, dv, e->tip_u, e->tip_v, e->end_u[0], e->end_v[0], e->il[0]),
                     segment2(du, dv, e->tip_u, e->tip_v, e->end_u[1], e->end_v[1], e->il[1]));
    }
    // Spirale d'Archimède : rayon proportionnel à l'angle, on cherche la spire
    // la plus proche.
    const float turn = 2 * PI_F, max = SPIRAL_TURNS * 2 * PI_F, k = SPIRAL_RADIUS / (SPIRAL_TURNS * 2 * PI_F);
    float r = fsqrt(du * du + dv * dv);
    float phase = fast_angle(dv, du) + e->spin;
    phase -= turn * ifloor(phase * (1 / turn));
    float th = phase + turn * ifloor((r * (1 / k) - phase) * (1 / turn) + 0.5f);
    if (th < 0) th = phase;
    if (th > max) th -= turn;
    float d = r - k * th;
    return d * d;
}

static inline void shade_eye(uint16_t *pixel, float u, float v, const void *shape)
{
    const eye_t *e = shape;
    float du = u - e->u, dv = v - e->v;
    if (du * du + dv * dv > e->reach2) return;
    if (e->hide > 0) {
        float width = e->glyph == ORB_GAG_TICKLE ? CHEVRON_WIDTH : SPIRAL_WIDTH;
        float d2 = glyph2(e, du, dv), out = width + EDGE;
        if (d2 < out * out)
            blend(pixel, EYE, SOLID(EYE), clampf(0.5f - (fsqrt(d2) - width) * ORB_RADIUS, 0, 1) * e->hide);
    }
    if (e->alpha > 0) {
        float lu = du * e->cr + dv * e->sr, lv = -du * e->sr + dv * e->cr;
        float cover = oval_cover(&e->body, lu, fmaxf(fabsf(lv) - e->straight, 0));
        if (cover > 0) {
            blend(pixel, EYE, SOLID(EYE), cover * e->alpha);
            if (e->glint > 0) {
                float g = oval_cover(&e->shine, lu + 0.3f * e->a, lv + 0.55f * e->b);
                blend(pixel, GLINT, SOLID(GLINT), g * cover * e->glint);
            }
        }
    }
    if (e->arc > 0) {
        const float out = ARC_WIDTH + EDGE, in = ARC_WIDTH - EDGE;
        float best = out * out;
        for (int i = 0; i + 1 < ARC_POINTS; i++) {
            float ax = e->arc_u[i], ay = e->arc_v[i];
            float bx = e->arc_u[i + 1] - ax, by = e->arc_v[i + 1] - ay;
            float h = clampf(((du - ax) * bx + (dv - ay) * by) * e->arc_il[i], 0, 1);
            float ex = du - ax - bx * h, ey = dv - ay - by * h;
            best = fminf(best, ex * ex + ey * ey);
        }
        if (best >= out * out) return;
        float cover = best <= in * in ? 1 : clampf(0.5f - (fsqrt(best) - ARC_WIDTH) * ORB_RADIUS, 0, 1);
        blend(pixel, EYE, SOLID(EYE), cover * e->arc);
    }
}

typedef struct { float v; oval_t oval; } mouth_t;

static inline void shade_mouth(uint16_t *pixel, float u, float v, const void *shape)
{
    const mouth_t *m = shape;
    blend(pixel, EYE, SOLID(EYE), oval_cover(&m->oval, u, v - m->v));
}

static orb_rect_t draw_eye(orb_t *orb, const view_t *view, const eye_t *e)
{
    float ru = fmaxf(e->a, e->b * fabsf(e->sr) + e->a), rv = fmaxf(e->a, e->b);
    if (e->arc > 0) ru = fmaxf(ru, 0.15f), rv = fmaxf(rv, 0.27f);
    if (e->hide > 0) {
        float reach = e->glyph == ORB_GAG_TICKLE ? 0.27f : SPIRAL_RADIUS + 0.04f;
        ru = fmaxf(ru, reach), rv = fmaxf(rv, reach);
    }
    orb_rect_t r = bounds(view, e->u, e->v, ru, rv);
    if (r.x1 <= r.x2) raster(orb, view, r, shade_eye, e);
    return r;
}

static eye_t make_eye(const orb_t *orb, int side, float height, float arc, float shut)
{
    const orb_face_t *f = &orb->face;
    float drop = cube(fmaxf(0, sinf(orb->time * 1.1f)));
    float hs = 1 - 0.65f * orb->sleep - 0.3f * orb->sleep * drop;
    float rot = -side * f->rot;
    float cross = orb->cross;
    float wide = orb->gag == ORB_GAG_STARTLE ? 1 + 0.4f * fmaxf(0, 1 - 1.6f * gag_progress(orb)) : 1;
    eye_t e = {
        .u = sinf(side * (EYE_LON - 0.13f * cross)), .v = sinf(EYE_LAT),
        .cr = cosf(rot), .sr = sinf(rot),
        .a = EYE_A * (1 - 0.3f * cross) * wide,
        .b = fmaxf(0.02f, EYE_B * (1 - 0.35f * cross) * wide * hs * f->h * height * (1 - shut * 0.94f)),
    };
    float cap = fminf(e.a, e.b);
    e.straight = fmaxf(0, e.b - cap);
    e.body = make_oval(e.a, cap);
    e.shine = make_oval(0.22f * e.a, 0.32f * e.a);
    float reach = fmaxf(e.a, e.b) + 2 * EDGE;
    if (arc < 0.55f) {
        e.alpha = fmaxf(0, 1 - arc * 1.8f);
        e.glint = e.b > 0.1f ? e.alpha * 0.5f : 0;
    }
    if (arc > 0.45f) {
        e.arc = clampf(arc * 1.8f - 0.8f, 0, 1);
        reach = fmaxf(reach, 0.28f);
        float length = EYE_B * 0.42f;
        for (int i = 0; i < ARC_POINTS; i++) {
            float u = (i / (float)(ARC_POINTS - 1) - 0.5f) * length;
            float n = 2 * u / length;
            float v = 0.17f - 0.4f * length * (1 - n * n);
            e.arc_u[i] = u * e.cr - v * e.sr;
            e.arc_v[i] = u * e.sr + v * e.cr;
        }
        for (int i = 0; i + 1 < ARC_POINTS; i++) {
            float bx = e.arc_u[i + 1] - e.arc_u[i], by = e.arc_v[i + 1] - e.arc_v[i];
            e.arc_il[i] = 1 / (bx * bx + by * by);
        }
    }
    if (orb->gag == ORB_GAG_TICKLE || orb->gag == ORB_GAG_DIZZY) {
        e.glyph = orb->gag;
        e.hide = gag_envelope(orb);
    }
    if (e.hide > 0) { // le dessin remplace l'oeil
        float keep = 1 - e.hide;
        e.alpha *= keep, e.glint *= keep, e.arc *= keep;
        reach = fmaxf(reach, 0.27f);
        float sg = -side, q = CHEVRON;
        float tu = q * sg, eu = -q * sg;
        e.tip_u = tu * e.cr, e.tip_v = tu * e.sr;
        for (int i = 0; i < 2; i++) {
            float ev = (i ? 1.1f : -1.1f) * q;
            e.end_u[i] = eu * e.cr - ev * e.sr;
            e.end_v[i] = eu * e.sr + ev * e.cr;
            float bx = e.end_u[i] - e.tip_u, by = e.end_v[i] - e.tip_v;
            e.il[i] = 1 / (bx * bx + by * by);
        }
        e.spin = fmodf(orb->time * 9, 2 * PI_F);
    }
    e.reach2 = reach * reach;
    return e;
}

static orb_rect_t draw_mouth(orb_t *orb, const view_t *view, float talk)
{
    orb_rect_t none = { 1, 1, 0, 0 };
    float a = 0.07f, half = 0.015f + 0.09f * talk;
    bool shown = talk > 0.04f;
    if (orb->gag == ORB_GAG_TICKLE && gag_envelope(orb) > 0.05f) { // rire
        a = 0.11f, half = 0.04f + 0.07f * fabsf(sinf(orb->time * 22));
        shown = true;
    } else if (orb->gag == ORB_GAG_STARTLE && 1 - 1.6f * gag_progress(orb) > 0.05f) { // « o » de surprise
        a = 0.045f, half = 0.06f * (1 - 1.6f * gag_progress(orb));
        shown = true;
    }
    if (!shown) return none;
    float b = half * cosf(MOUTH_LAT);
    mouth_t m = { sinf(MOUTH_LAT), make_oval(a, b) };
    orb_rect_t r = bounds(view, 0, m.v, a, b);
    if (r.x1 <= r.x2) raster(orb, view, r, shade_mouth, &m);
    return r;
}

int orb_frame(orb_t *orb, float dt, orb_mood_t mood, bool talking, float amp,
              orb_rect_t dirty[ORB_PARTS])
{
    dt = clampf(dt, 0, 0.1f);
    animate(orb, dt, mood, talking, amp);
    const orb_face_t *f = &orb->face;

    // Halo : vert à l'écoute, bleu sinon. Trois paliers seulement, car le
    // repeindre oblige à retransmettre toute l'image à l'écran.
    bool listening = mood == ORB_LISTENING;
    int level = (int)(clampf(f->halo, 0, 1) * 2 + 0.5f);
    int key = level ? level * 2 + listening : 0;
    bool halo_changed = key != orb->halo_key;

    float drop = cube(fmaxf(0, sinf(orb->time * 1.1f)));
    float follow = 1 - f->arc * 0.8f;
    float gx = f->gx * 0.5f + orb->gaze_x * follow, gy = f->gy * 0.5f + orb->gaze_y * follow;
    float mx = gx * 0.7f, my = gy * 0.62f + 0.03f + orb->sleep * (0.12f + 0.25f * drop);
    float th = fsqrt(mx * mx + my * my);
    float az = f->az + orb->sleep * 0.04f * sinf(orb->time * 0.9f) +
               sinf(orb->time * 0.8f) * 0.01f * (talking ? 3 : 1);
    float widen = 1 + 0.2f * orb->hear; // les yeux s'écarquillent avec la voix entendue

    // Réactions. Secousses : le visage seul. Saut de surprise : toute la boule,
    // que l'appelant déplace (retransmettre l'image entière est plus lent).
    float ge = gag_envelope(orb), jx = 0, jy = 0;
    int lift = 0;
    if (orb->gag == ORB_GAG_DIZZY) {
        az += sinf(orb->time * 7) * 0.14f * ge;
        jx = sinf(orb->time * 3.5f) * 0.1f * ORB_RADIUS * ge;
    } else if (orb->gag == ORB_GAG_TICKLE) {
        az += sinf(orb->time * 34) * 0.06f * ge;
        jx = sinf(orb->time * 41) * 0.025f * ORB_RADIUS * ge;
        jy = -fabsf(sinf(orb->time * 14)) * 0.06f * ORB_RADIUS * ge;
    } else if (orb->gag == ORB_GAG_STARTLE) {
        float u = gag_progress(orb);
        lift = -(int)(sinf(fminf(1, u / 0.45f) * PI_F) * 0.3f * ORB_RADIUS * (1 - 0.4f * u) + 0.5f);
    }
    orb->lift = lift;
    float pose[13] = { mx, my, az, f->sink, f->h * widen, f->hl, f->hr, f->rot,
                       orb->arc_l, orb->arc_r, fmaxf(orb->blink, orb->sleep * drop), orb->mouth, orb->cross };
    // Une réaction change à chaque image, et laisse une dernière image à effacer.
    bool moved = !orb->started || orb->gag || orb->gag_drawn;
    orb->gag_drawn = orb->gag != ORB_GAG_NONE;
    for (int i = 0; i < 13; i++) moved |= fabsf(pose[i] - orb->pose[i]) > 0.006f;
    if (!moved && !halo_changed) return 0;
    memcpy(orb->pose, pose, sizeof(pose));
    orb->started = true;

    // Efface l'ancien visage.
    orb_rect_t old[ORB_PARTS];
    memcpy(old, orb->drawn, sizeof(old));
    for (int p = 0; p < ORB_PARTS; p++) {
        for (int y = old[p].y1; old[p].x1 <= old[p].x2 && y <= old[p].y2; y++) {
            memcpy(&orb->frame[y * ORB_SIZE + old[p].x1], &orb->base[y * ORB_SIZE + old[p].x1],
                   (old[p].x2 - old[p].x1 + 1) * sizeof(uint16_t));
        }
    }
    if (halo_changed) {
        orb->halo_key = key;
        paint_halo(orb, listening ? HALO_GREEN : HALO_BLUE,
                   level * 0.5f * (listening ? 0.55f : 0.36f));
    }

    view_t view = {
        .kx = th > 1e-4f ? -my / th : 0, .ky = th > 1e-4f ? mx / th : 0,
        .c = cosf(th), .s = sinf(th),
        .cz = cosf(az), .sz = sinf(az),
        .cx = CENTER + jx,
        .cy = CENTER + f->sink * ORB_RADIUS + jy,
    };
    float depth;
    forward(&view, 0, EYE_LAT, &orb->face_x, &orb->face_y, &depth);
    eye_t left = make_eye(orb, -1, f->hl * widen, orb->arc_l, orb->blink);
    eye_t right = make_eye(orb, 1, f->hr * widen, orb->arc_r, orb->blink);
    orb->drawn[0] = draw_eye(orb, &view, &left);
    orb->drawn[1] = draw_eye(orb, &view, &right);
    orb->drawn[2] = draw_mouth(orb, &view, talking ? orb->mouth : 0);

    if (halo_changed) {
        dirty[0] = (orb_rect_t){ 0, 0, ORB_SIZE - 1, ORB_SIZE - 1 };
        return 1;
    }
    int count = 0;
    for (int p = 0; p < ORB_PARTS; p++) {
        orb_rect_t r = old[p];
        if (orb->drawn[p].x1 <= orb->drawn[p].x2)
            rect_add(&r, orb->drawn[p].x1, orb->drawn[p].y1, orb->drawn[p].x2, orb->drawn[p].y2);
        if (r.x1 <= r.x2) dirty[count++] = r;
    }
    return count;
}

static bool word_char(char c)
{
    return isalnum((unsigned char)c) || c == '_';
}

// Cherche l'un des mots ou groupes de mots, en entier et sans tenir compte de
// la casse. « * » final : début de mot suffisant.
static bool contains(const char *text, const char *const *words)
{
    for (; *words; words++) {
        for (const char *start = text; *start; start++) {
            if (start != text && word_char(start[-1])) continue;
            const char *t = start, *w = *words;
            while (*w && *w != '*' && tolower((unsigned char)*t) == *w) t++, w++;
            if (*w == '*' || (!*w && !word_char(*t))) return true;
        }
    }
    return false;
}

orb_mood_t orb_emotion(const char *text)
{
    static const char *const sorry[] = { "sorry", "oops", "my bad", "no worries", "don't worry",
                                         "it's okay", "it's ok", NULL };
    static const char *const sad[] = { "unfortunately", "that's sad", "too bad", NULL };
    static const char *const delighted[] = { "excellent", "perfect", "well done", "congrat*", "amazing",
                                             "fantastic", "awesome", "wonderful", "brilliant",
                                             "impressive", "great job", "good job", NULL };
    static const char *const happy[] = { "great", "nice", "good", "cool", "love", "glad", "happy", "fun",
                                         "enjoy*", "welcome", "thank", "thanks", "thank you", "hello",
                                         "hi there", "sounds", NULL };
    // Avant « sorry » : sinon la formule de compassion n'est jamais reconnue.
    static const char *const compassion[] = { "i'm sorry to hear", NULL };
    if (contains(text, compassion) || contains(text, sad)) return ORB_SAD;
    if (contains(text, sorry)) return ORB_SORRY;
    if (contains(text, delighted)) return ORB_DELIGHTED;
    if (contains(text, happy)) return ORB_HAPPY;
    size_t n = strlen(text);
    while (n && isspace((unsigned char)text[n - 1])) n--;
    return n && text[n - 1] == '?' ? ORB_CURIOUS : ORB_NEUTRAL;
}
