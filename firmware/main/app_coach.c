#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "app_coach.h"
#include "app_shell.h"
#include "mc_coach.h"
#include "orb.h"
#include "svc_audio.h"
#include "svc_wifi.h"
#include "ui_theme.h"

#define FRAME_MS 50
#define ORB_PIXELS (ORB_SIZE * ORB_SIZE)

static const char *TAG = "coach";

// Doit rester identique à TOPICS dans server/kiosk_coach.py.
static const char *const TOPICS[] = {
    "Free talk", "Daily life", "Travel", "Work", "Hobbies", "Food", "Current events",
    "Job interview", "Movies & music", "Technology", "Health & sport",
};

typedef enum { COACH_IDLE, COACH_LISTENING, COACH_THINKING, COACH_SPEAKING, COACH_ERROR } coach_state_t;

// Une conversation : partagée entre la page (LVGL) et sa tâche, qui la libère
// après la destruction de la page. La tâche ne touche jamais à LVGL.
typedef struct {
    const char *topic;
    TaskHandle_t task;
    volatile coach_state_t state;
    volatile voice_ctl_t ctl;
    volatile bool closed;   // page quittée
    volatile bool released; // la page n'accédera plus à la structure
    const char *volatile error;
    mc_coach_history_t history;
    volatile orb_mood_t mood; // humeur de la réplique en cours
    // Animation (LVGL seulement).
    lv_obj_t *face;
    lv_obj_t *image;
    lv_obj_t *message;
    orb_t orb;
    lv_image_dsc_t picture;
    uint16_t *frame, *base;
    uint8_t *falloff;
    int64_t last_us;
    uint32_t frames_drawn, render_us, render_max_us;
} session_t;

static void wait_state(session_t *s, coach_state_t state)
{
    ulTaskNotifyTake(pdTRUE, 0); // oublie les appuis anciens
    s->state = state;
}

// Appelés par la tâche de conversation pendant un tour.
static void turn_phase(void *ctx, mc_coach_phase_t phase)
{
    session_t *s = ctx;
    if (phase == MC_COACH_THINKING) s->mood = ORB_NEUTRAL; // avant la première phrase
    s->state = phase == MC_COACH_LISTENING ? COACH_LISTENING
             : phase == MC_COACH_SPEAKING  ? COACH_SPEAKING
                                           : COACH_THINKING;
}

static void turn_sentence(void *ctx, const char *text)
{
    session_t *s = ctx;
    orb_mood_t mood = orb_emotion(text);
    if (mood != ORB_NEUTRAL) s->mood = mood;
}

static void coach_task(void *arg)
{
    session_t *s = arg;
    bool greet = true; // le coach parle en premier
    bool wait = false;
    while (!s->closed) {
        if (wait) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            if (s->closed) break;
        }
        wait = true;

        s->ctl = VOICE_GO;
        if (s->closed) break;
        const mc_coach_io_t io = {
            .topic = s->topic, .listen = !greet, .ctl = &s->ctl, .closed = &s->closed,
            .phase = turn_phase, .sentence = turn_sentence, .ctx = s,
        };
        bool spoke = false;
        const char *error = NULL;
        esp_err_t err = mc_coach_turn(&io, &s->history, &spoke, &error);
        if (s->closed) break;
        if (err != ESP_OK) {
            s->error = error;
            wait_state(s, COACH_ERROR);
            continue;
        }
        if (!spoke) {
            wait_state(s, COACH_IDLE);
            continue;
        }
        greet = false;
        wait = false; // à l'élève de répondre
    }
    while (!s->released) vTaskDelay(pdMS_TO_TICKS(10));
    heap_caps_free(s);
    vTaskDelete(NULL);
}

static void conversation_tap(session_t *s)
{
    switch (s->state) {
    case COACH_LISTENING:
        s->ctl = VOICE_FINISH;
        break;
    case COACH_SPEAKING:
        s->ctl = VOICE_ABORT; // coupe la parole et écoute
        break;
    case COACH_IDLE:
    case COACH_ERROR:
        if (s->task) xTaskNotifyGive(s->task);
        break;
    default:
        break;
    }
}

// Le doigt sur l'avatar : réactions, et un simple toucher pilote la conversation.
static void face_touched(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    orb_touch_t phase;
    if (code == LV_EVENT_PRESSED) phase = ORB_PRESS;
    else if (code == LV_EVENT_PRESSING) phase = ORB_DRAG;
    else if (code == LV_EVENT_RELEASED) phase = ORB_RELEASE;
    else if (code == LV_EVENT_PRESS_LOST) phase = ORB_CANCEL;
    else return;
    lv_indev_t *indev = lv_indev_active();
    if (!indev) return;
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    lv_area_t at;
    lv_obj_get_coords(s->image, &at);
    // Position sans le saut dû à une réaction.
    float x = point.x - at.x1, y = point.y - (at.y1 - s->orb.lift);
    if (orb_touch(&s->orb, phase, x, y, lv_tick_get())) conversation_tap(s);
}

// Temps de dessin moyen et maximal, pour surveiller la fluidité.
static void measure(session_t *s, int64_t us)
{
    s->render_us += (uint32_t)us;
    if (us > s->render_max_us) s->render_max_us = (uint32_t)us;
    if (++s->frames_drawn < 100) return;
    ESP_LOGI(TAG, "Orbe : %u us par image (max %u)", (unsigned)(s->render_us / s->frames_drawn),
             (unsigned)s->render_max_us);
    s->frames_drawn = s->render_us = s->render_max_us = 0;
}

static void face_tick(lv_timer_t *timer)
{
    lv_obj_t *page = lv_timer_get_user_data(timer);
    session_t *s = lv_obj_get_user_data(page);
    coach_state_t state = s->state;
    orb_mood_t mood = state == COACH_LISTENING ? ORB_LISTENING
                    : state == COACH_THINKING  ? ORB_THINKING
                    : state == COACH_SPEAKING  ? s->mood
                    : state == COACH_ERROR     ? ORB_SAD
                                               : ORB_NEUTRAL;
    int64_t now = esp_timer_get_time();
    float dt = s->last_us ? (now - s->last_us) / 1e6f : 0;
    s->last_us = now;

    orb_rect_t dirty[ORB_PARTS];
    int lift = s->orb.lift;
    int count = orb_frame(&s->orb, dt, mood, state == COACH_SPEAKING, svc_audio_level() / 100.0f, dirty);
    if (s->orb.lift != lift) {
        lv_obj_set_style_translate_y(s->image, s->orb.lift, 0);
        lv_obj_update_layout(s->image); // coordonnées à jour avant d'invalider
    }
    if (count) {
        measure(s, esp_timer_get_time() - now);
        lv_area_t at;
        lv_obj_get_coords(s->image, &at);
        for (int i = 0; i < count; i++) {
            lv_area_t area = { at.x1 + dirty[i].x1, at.y1 + dirty[i].y1,
                               at.x1 + dirty[i].x2, at.y1 + dirty[i].y2 };
            lv_obj_invalidate_area(s->image, &area);
        }
    }

    const char *error = state == COACH_ERROR ? s->error : NULL;
    if (!error) {
        lv_obj_add_flag(s->message, LV_OBJ_FLAG_HIDDEN);
    } else if (lv_obj_has_flag(s->message, LV_OBJ_FLAG_HIDDEN)) {
        lv_label_set_text(s->message, error);
        lv_obj_remove_flag(s->message, LV_OBJ_FLAG_HIDDEN);
    }
}

static void free_picture(session_t *s)
{
    heap_caps_free(s->frame);
    heap_caps_free(s->base);
    heap_caps_free(s->falloff);
}

static bool create_picture(session_t *s)
{
    s->frame = heap_caps_malloc(ORB_PIXELS * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    s->base = heap_caps_malloc(ORB_PIXELS * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    s->falloff = heap_caps_malloc(ORB_PIXELS, MALLOC_CAP_SPIRAM);
    if (!s->frame || !s->base || !s->falloff) {
        free_picture(s);
        return false;
    }
    orb_init(&s->orb, s->frame, s->base, s->falloff, esp_random());
    s->picture = (lv_image_dsc_t){
        .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                    .w = ORB_SIZE, .h = ORB_SIZE, .stride = ORB_SIZE * sizeof(uint16_t) },
        .data_size = ORB_PIXELS * sizeof(uint16_t),
        .data = (const uint8_t *)s->frame,
    };
    return true;
}

static void conversation_closed(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    s->closed = true;
    s->ctl = VOICE_ABORT;
    svc_wifi_low_latency(false);
    free_picture(s); // seule la page, en cours de destruction, les utilisait
    if (!s->task) {
        heap_caps_free(s);
        return;
    }
    xTaskNotifyGive(s->task);
    s->released = true; // dernier accès
}

static void open_conversation(lv_event_t *e)
{
    const char *topic = lv_event_get_user_data(e);
    session_t *s = heap_caps_calloc(1, sizeof(*s), MALLOC_CAP_SPIRAM);
    if (!s) return;
    if (!create_picture(s)) {
        ESP_LOGE(TAG, "Memoire insuffisante pour l'avatar");
        heap_caps_free(s);
        return;
    }
    lv_obj_t *page = shell_open(topic);
    if (!page) {
        free_picture(s);
        heap_caps_free(s);
        return;
    }
    svc_wifi_low_latency(true);
    s->topic = topic;
    s->state = COACH_THINKING;
    lv_obj_set_style_pad_all(page, 0, 0);
    lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_user_data(page, s);

    s->face = lv_obj_create(page);
    lv_obj_remove_style_all(s->face);
    lv_obj_set_size(s->face, LV_PCT(100), LV_PCT(100));
    // Les glissements restent sur l'avatar, rien ne défile.
    lv_obj_remove_flag(s->face, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN);
    lv_obj_add_flag(s->face, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s->face, face_touched, LV_EVENT_ALL, s);

    s->image = lv_image_create(s->face); // non cliquable : l'appui va à s->face
    lv_image_set_src(s->image, &s->picture);
    lv_obj_center(s->image);

    s->message = ui_label(s->face, "", COLOR_ERROR, &lv_font_montserrat_16);
    lv_obj_add_flag(s->message, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_align(s->message, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s->message, LV_ALIGN_BOTTOM_MID, 0, -10);

    lv_obj_update_layout(page); // position de l'image connue dès la première image

    // La minuterie d'abord : ses ressources sont libérées avant la session.
    shell_page_timer(page, face_tick, FRAME_MS);
    lv_obj_add_event_cb(page, conversation_closed, LV_EVENT_DELETE, s);

    if (xTaskCreate(coach_task, "coach", 8192, s, 4, &s->task) != pdPASS) {
        s->task = NULL;
        s->error = "Memoire insuffisante";
        s->state = COACH_ERROR;
    }
}

void app_coach_open(void)
{
    lv_obj_t *page = shell_open("English Coach");
    if (!page) return;
    mc_coach_warm(); // le modèle se réveille pendant le choix du sujet
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_ROW_WRAP);
    for (size_t i = 0; i < sizeof(TOPICS) / sizeof(TOPICS[0]); i++) {
        lv_obj_t *button = ui_button(page, TOPICS[i], open_conversation, (void *)TOPICS[i]);
        lv_obj_set_size(button, 221, 55);
    }
}
