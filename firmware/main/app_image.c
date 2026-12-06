#include <stdio.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <math.h>
#include "esp_lcd_touch.h"
#include "jpeg_decoder.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "app_image.h"
#include "app_shell.h"
#include "mc_image.h"
#include "svc_audio.h"
#include "ui_theme.h"

static const char *TAG = "app_image";

#define POLL_MS 3000
#define GENERATION_TIMEOUT_MS (6 * 60 * 1000)

typedef enum { VIEW_FORM, VIEW_WORKING, VIEW_IMAGE } view_t;
typedef enum { JOB_GENERATE, JOB_LATEST, JOB_OPTIONS, JOB_DICTATE } job_kind_t;

typedef struct {
    lv_obj_t *form, *working, *shown;
    lv_obj_t *prompt, *status, *error, *image, *style_pick, *model_pick, *mic;
    mc_image_list_t styles, models; // models.id[0] est « par défaut » (vide)
    lv_image_dsc_t picture;
    lv_timer_t *touch_timer;
    // Zoom et position du centre de l'image dans la zone d'affichage.
    float zoom, cx, cy;
    int touches;                // points posés au dernier passage
    lv_point_t last[2], start;
    bool moved;
    uint16_t *pixels;
    // Partagé avec la tâche : lu et écrit sous le verrou LVGL seulement.
    bool closed, busy, cancel, dictating;
    volatile voice_ctl_t ctl; // consigne donnée à l'écoute du micro
    job_kind_t kind;
    char text[256];
    char style_id[MC_IMAGE_ID_LEN], model_id[MC_IMAGE_ID_LEN]; // choix copiés pour la tâche
} session_t;

static void show_view(session_t *s, view_t view)
{
    (view == VIEW_FORM ? lv_obj_remove_flag : lv_obj_add_flag)(s->form, LV_OBJ_FLAG_HIDDEN);
    (view == VIEW_WORKING ? lv_obj_remove_flag : lv_obj_add_flag)(s->working, LV_OBJ_FLAG_HIDDEN);
    (view == VIEW_IMAGE ? lv_obj_remove_flag : lv_obj_add_flag)(s->shown, LV_OBJ_FLAG_HIDDEN);
}

static void drop_pixels(session_t *s)
{
    if (!s->pixels) return;
    lv_image_set_src(s->image, NULL);
    lv_image_cache_drop(&s->picture);
    heap_caps_free(s->pixels);
    s->pixels = NULL;
}

// Sous verrou LVGL. Retourne false si la page a disparu.
static bool ui_lock(session_t *s)
{
    bsp_display_lock(0);
    if (s->closed) {
        bsp_display_unlock();
        return false;
    }
    return true;
}

static void set_status(session_t *s, const char *text)
{
    if (!ui_lock(s)) return;
    char ascii[MC_IMAGE_MSG_LEN * 2];
    ui_ascii(ascii, sizeof(ascii), text);
    lv_label_set_text(s->status, ascii);
    bsp_display_unlock();
}

// Message sous les boutons : information ou erreur.
static void note(session_t *s, const char *text, bool is_error)
{
    if (!ui_lock(s)) return;
    char ascii[MC_IMAGE_MSG_LEN * 2];
    ui_ascii(ascii, sizeof(ascii), text);
    lv_label_set_text(s->error, ascii);
    lv_obj_set_style_text_color(s->error, is_error ? COLOR_ERROR : COLOR_TEXT, 0);
    bsp_display_unlock();
}

static void fail(session_t *s, const char *text)
{
    if (!ui_lock(s)) return;
    char ascii[MC_IMAGE_MSG_LEN * 2];
    ui_ascii(ascii, sizeof(ascii), text[0] ? text : "Echec");
    lv_label_set_text(s->error, ascii);
    show_view(s, VIEW_FORM);
    bsp_display_unlock();
}

#define ZOOM_MAX 6.0f
#define TAP_SLOP 12

static float cover_scale(session_t *s)
{
    float w = lv_obj_get_width(s->shown), h = lv_obj_get_height(s->shown);
    float sx = w / s->picture.header.w, sy = h / s->picture.header.h;
    return sx > sy ? sx : sy; // l'image remplit toute la zone, quitte à déborder
}

// Garde l'image couvrant la zone, puis la dessine.
static void apply_view(session_t *s)
{
    float w = lv_obj_get_width(s->shown), h = lv_obj_get_height(s->shown);
    float iw = s->picture.header.w, ih = s->picture.header.h;
    float total = cover_scale(s) * s->zoom;
    float hw = iw * total / 2, hh = ih * total / 2;
    if (hw * 2 > w) s->cx = fminf(fmaxf(s->cx, w - hw), hw); else s->cx = w / 2;
    if (hh * 2 > h) s->cy = fminf(fmaxf(s->cy, h - hh), hh); else s->cy = h / 2;
    lv_image_set_scale(s->image, (int)(total * 256));
    lv_obj_set_pos(s->image, (int)(s->cx - iw / 2), (int)(s->cy - ih / 2));
}

static void reset_view(session_t *s)
{
    s->zoom = 1;
    s->cx = lv_obj_get_width(s->shown) / 2.0f;
    s->cy = lv_obj_get_height(s->shown) / 2.0f;
    apply_view(s);
}

// Lit les deux premiers doigts directement sur le contrôleur : LVGL n'en suit qu'un.
static int read_touches(lv_point_t out[2])
{
    lv_indev_t *indev = bsp_display_get_input_dev();
    void *ctx = indev ? lv_indev_get_driver_data(indev) : NULL;
    if (!ctx) return 0;
    esp_lcd_touch_handle_t handle = *(esp_lcd_touch_handle_t *)ctx; // premier champ du contexte esp_lvgl_port
    esp_lcd_touch_point_data_t data[2];
    uint8_t count = 0;
    if (esp_lcd_touch_get_data(handle, data, &count, 2) != ESP_OK) return 0;
    for (int i = 0; i < count && i < 2; i++) {
        out[i] = (lv_point_t){ data[i].x, data[i].y };
        lv_display_rotate_point(lv_display_get_default(), &out[i]);
    }
    return count > 2 ? 2 : count;
}

static void touch_tick(lv_timer_t *timer)
{
    session_t *s = lv_timer_get_user_data(timer);
    if (lv_obj_has_flag(s->shown, LV_OBJ_FLAG_HIDDEN) || !s->pixels) return;
    lv_point_t p[2];
    int n = read_touches(p);
    lv_area_t box;
    lv_obj_get_coords(s->shown, &box);
    for (int i = 0; i < n; i++) {
        p[i].x -= box.x1;
        p[i].y -= box.y1;
    }
    if (n > 0 && s->touches == 0) {
        s->moved = false;
        s->start = p[0];
    } else if (n == 2 && s->touches == 2) {
        float d0 = hypotf(s->last[0].x - s->last[1].x, s->last[0].y - s->last[1].y);
        float d1 = hypotf(p[0].x - p[1].x, p[0].y - p[1].y);
        if (d0 > 20 && d1 > 20) {
            float zoom = fminf(fmaxf(s->zoom * d1 / d0, 1.0f), ZOOM_MAX);
            float r = zoom / s->zoom;
            float m0x = (s->last[0].x + s->last[1].x) / 2.0f, m0y = (s->last[0].y + s->last[1].y) / 2.0f;
            float m1x = (p[0].x + p[1].x) / 2.0f, m1y = (p[0].y + p[1].y) / 2.0f;
            s->zoom = zoom;
            s->cx = m1x + (s->cx - m0x) * r;
            s->cy = m1y + (s->cy - m0y) * r;
            s->moved = true;
            apply_view(s);
        }
    } else if (n == 1 && s->touches == 1) {
        if (!s->moved && (abs(p[0].x - s->start.x) > TAP_SLOP || abs(p[0].y - s->start.y) > TAP_SLOP)) {
            s->moved = true;
        }
        if (s->moved) {
            s->cx += p[0].x - s->last[0].x;
            s->cy += p[0].y - s->last[0].y;
            apply_view(s);
        }
    } else if (n == 2) {
        s->moved = true; // un deuxième doigt vient d'arriver
    }
    for (int i = 0; i < n; i++) s->last[i] = p[i];
    s->touches = n;
}

// Décode le JPEG en RGB565 dans la PSRAM, puis l'affiche.
static void show_jpeg(session_t *s, uint8_t *jpeg, size_t len)
{
    esp_jpeg_image_cfg_t cfg = { .indata = jpeg, .indata_size = len, .out_format = JPEG_IMAGE_FORMAT_RGB565 };
    esp_jpeg_image_output_t info;
    if (esp_jpeg_get_image_info(&cfg, &info) != ESP_OK) {
        fail(s, "Image illisible");
        return;
    }
    uint16_t *pixels = heap_caps_malloc(info.output_len, MALLOC_CAP_SPIRAM);
    if (!pixels) {
        fail(s, "Memoire insuffisante");
        return;
    }
    cfg.outbuf = (uint8_t *)pixels;
    cfg.outbuf_size = info.output_len;
    if (esp_jpeg_decode(&cfg, &info) != ESP_OK) {
        heap_caps_free(pixels);
        fail(s, "Decodage JPEG impossible");
        return;
    }
    if (!ui_lock(s)) {
        heap_caps_free(pixels);
        return;
    }
    drop_pixels(s);
    s->pixels = pixels;
    s->picture = (lv_image_dsc_t){
        .header = { .magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565,
                    .w = info.width, .h = info.height, .stride = info.width * sizeof(uint16_t) },
        .data_size = info.output_len,
        .data = (const uint8_t *)pixels,
    };
    lv_image_set_src(s->image, &s->picture);
    lv_obj_set_size(s->image, info.width, info.height);
    lv_image_set_pivot(s->image, info.width / 2, info.height / 2);
    show_view(s, VIEW_IMAGE);
    lv_obj_update_layout(s->shown);
    reset_view(s);
    s->touches = 0;
    bsp_display_unlock();
}

static void fetch_and_show(session_t *s, const char *ref, bool gallery)
{
    set_status(s, "Telechargement de l'image...");
    uint8_t *jpeg = NULL;
    size_t len = 0;
    if (mc_image_fetch(ref, gallery, &jpeg, &len) != ESP_OK) {
        fail(s, "Image introuvable sur Mission Control");
        return;
    }
    show_jpeg(s, jpeg, len);
    heap_caps_free(jpeg);
}

static bool cancelled(session_t *s)
{
    bool value;
    if (!ui_lock(s)) return true;
    value = s->cancel;
    bsp_display_unlock();
    return value;
}

static void generate(session_t *s)
{
    char job[MC_IMAGE_JOB_LEN] = "", msg[MC_IMAGE_MSG_LEN] = "";
    if (mc_image_generate(s->text, s->style_id, s->model_id, job, msg) != ESP_OK) {
        fail(s, msg[0] ? msg : "Mission Control inaccessible");
        return;
    }
    ESP_LOGI(TAG, "Job %s", job);
    int waited = 0;
    int errors = 0;
    while (waited < GENERATION_TIMEOUT_MS) {
        if (cancelled(s)) {
            mc_image_cancel(job);
            fail(s, "Generation annulee");
            return;
        }
        mc_image_state_t state = MC_IMAGE_PENDING;
        msg[0] = '\0';
        if (mc_image_status(job, &state, msg) != ESP_OK) {
            if (++errors >= 5) {
                fail(s, msg[0] ? msg : "Suivi de la generation impossible");
                return;
            }
        } else {
            errors = 0;
            if (state == MC_IMAGE_DONE) {
                fetch_and_show(s, job, false);
                return;
            }
            if (state == MC_IMAGE_FAILED) {
                fail(s, msg[0] ? msg : "Generation echouee");
                return;
            }
            if (state == MC_IMAGE_CANCELLED) {
                fail(s, "Generation annulee");
                return;
            }
            set_status(s, msg);
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
        waited += POLL_MS;
    }
    mc_image_cancel(job);
    fail(s, "Delai depasse");
}

// Remplit les deux listes depuis le serveur (hors verrou pour le réseau).
static void load_options(session_t *s)
{
    static mc_image_list_t styles, models;
    bool ok_styles = mc_image_styles(&styles) == ESP_OK;
    bool ok_models = mc_image_models(&models) == ESP_OK;
    if (!ui_lock(s)) return;
    if (ok_styles) {
        s->styles = styles;
        lv_dropdown_set_options(s->style_pick, s->styles.names);
        lv_dropdown_set_selected(s->style_pick, 0);
    }
    if (ok_models) {
        // Premier choix : le modèle par défaut du serveur.
        s->models.count = 1;
        s->models.id[0][0] = '\0';
        snprintf(s->models.names, sizeof(s->models.names), "Modele par defaut");
        for (int i = 0; i < models.count && s->models.count < MC_IMAGE_CHOICES; i++) {
            snprintf(s->models.id[s->models.count++], MC_IMAGE_ID_LEN, "%s", models.id[i]);
        }
        size_t used = strlen(s->models.names);
        const char *name = models.names;
        for (int i = 0; i < models.count; i++) {
            const char *end = strchr(name, '\n');
            int n = end ? (int)(end - name) : (int)strlen(name);
            used += snprintf(s->models.names + used, sizeof(s->models.names) - used, "\n%.*s", n, name);
            name = end ? end + 1 : name + n;
        }
        lv_dropdown_set_options(s->model_pick, s->models.names);
        lv_dropdown_set_selected(s->model_pick, 0);
    }
    bsp_display_unlock();
}

// Dictée : la voix est gardée en mémoire (15 s au plus) puis transcrite par Mission Control.
#define DICTATE_MAX_SAMPLES (SVC_VOICE_RATE * 15)

typedef struct {
    int16_t *pcm;
    size_t len;
} capture_t;

static void capture_block(void *ctx, const int16_t *mono, size_t frames)
{
    capture_t *c = ctx;
    if (c->len + frames > DICTATE_MAX_SAMPLES) frames = DICTATE_MAX_SAMPLES - c->len;
    memcpy(c->pcm + c->len, mono, frames * sizeof(int16_t));
    c->len += frames;
}

static void capture_pause(void *ctx, bool paused) {}

static char capture_hint(void *ctx)
{
    return 0;
}

static void set_mic_label(session_t *s, const char *text)
{
    if (!ui_lock(s)) return;
    lv_label_set_text(lv_obj_get_child(s->mic, 0), text);
    bsp_display_unlock();
}

static void dictate(session_t *s)
{
    capture_t capture = { .pcm = heap_caps_malloc(DICTATE_MAX_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM) };
    if (!capture.pcm) {
        note(s, "Memoire insuffisante", true);
        return;
    }
    note(s, "Parle maintenant, puis touche Stop (ou fais une pause)", false);
    set_mic_label(s, "Stop");
    const voice_sink_t sink = {
        .block = capture_block, .pause = capture_pause, .hint = capture_hint, .ctx = &capture,
    };
    int heard = svc_audio_voice_listen(&sink, &s->ctl);
    if (ui_lock(s)) {
        s->dictating = false;
        bsp_display_unlock();
    }
    set_mic_label(s, "Dicter");
    if (heard < 0) {
        note(s, "Micro indisponible", true);
    } else if (!heard) {
        note(s, "Rien entendu", true);
    } else {
        note(s, "Transcription...", false);
        char text[200] = "";
        if (mc_image_transcribe(capture.pcm, capture.len, text, sizeof(text)) != ESP_OK) {
            note(s, "Reconnaissance vocale indisponible", true);
        } else if (!text[0]) {
            note(s, "Je n'ai rien compris, reessaie", true);
        } else if (ui_lock(s)) {
            char ascii[sizeof(text)];
            ui_ascii(ascii, sizeof(ascii), text);
            if (lv_textarea_get_text(s->prompt)[0]) lv_textarea_add_text(s->prompt, " ");
            lv_textarea_add_text(s->prompt, ascii);
            lv_label_set_text(s->error, "");
            bsp_display_unlock();
        }
    }
    heap_caps_free(capture.pcm);
}

static void image_task(void *arg)
{
    session_t *s = arg;
    if (s->kind == JOB_OPTIONS) {
        load_options(s);
    } else if (s->kind == JOB_DICTATE) {
        dictate(s);
    } else if (s->kind == JOB_GENERATE) {
        generate(s);
    } else {
        char id[MC_IMAGE_JOB_LEN];
        if (mc_image_latest(id) != ESP_OK) {
            fail(s, "Galerie vide ou inaccessible");
        } else {
            fetch_and_show(s, id, true);
        }
    }
    bsp_display_lock(0);
    s->busy = false;
    bool orphan = s->closed;
    bsp_display_unlock();
    if (orphan) heap_caps_free(s); // la page a été fermée pendant le travail
    vTaskDelete(NULL);
}

static void start(session_t *s, job_kind_t kind)
{
    if (s->busy) {
        lv_label_set_text(s->error, "Un instant, chargement en cours...");
        return;
    }
    s->kind = kind;
    s->cancel = false;
    lv_label_set_text(s->error, "");
    lv_obj_set_style_text_color(s->error, COLOR_ERROR, 0);
    if (kind == JOB_OPTIONS || kind == JOB_DICTATE) {
        s->busy = true;
        if (xTaskCreate(image_task, "image", 8192, s, 4, NULL) != pdPASS) s->busy = false;
        return;
    }
    lv_label_set_text(s->status, kind == JOB_GENERATE ? "Envoi de la demande..." : "Recherche de la derniere image...");
    s->busy = true;
    if (xTaskCreate(image_task, "image", 8192, s, 4, NULL) != pdPASS) {
        s->busy = false;
        lv_label_set_text(s->error, "Memoire insuffisante");
        return;
    }
    show_view(s, VIEW_WORKING);
}

static void generate_clicked(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    const char *text = lv_textarea_get_text(s->prompt);
    if (!text[0]) {
        lv_label_set_text(s->error, "Decris d'abord l'image voulue");
        return;
    }
    snprintf(s->text, sizeof(s->text), "%s", text);
    int style = lv_dropdown_get_selected(s->style_pick), model = lv_dropdown_get_selected(s->model_pick);
    snprintf(s->style_id, sizeof(s->style_id), "%s", style < s->styles.count ? s->styles.id[style] : "");
    snprintf(s->model_id, sizeof(s->model_id), "%s", model < s->models.count ? s->models.id[model] : "");
    start(s, JOB_GENERATE);
}

static void dictate_clicked(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    if (s->dictating) {
        s->ctl = VOICE_FINISH; // envoyer ce qui a été dit
        return;
    }
    if (s->busy) {
        lv_label_set_text(s->error, "Un instant, chargement en cours...");
        return;
    }
    s->ctl = VOICE_GO;
    s->dictating = true;
    start(s, JOB_DICTATE);
    if (!s->busy) s->dictating = false; // la tâche n'a pas pu démarrer
}

static void latest_clicked(lv_event_t *e)
{
    start(lv_event_get_user_data(e), JOB_LATEST);
}

static void cancel_clicked(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    s->cancel = true;
    lv_label_set_text(s->status, "Annulation...");
}

static void image_tapped(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    if (s->moved) return; // fin d'un glissement ou d'un pincement
    if (s->zoom > 1.01f) {
        reset_view(s);
    } else {
        show_view(s, VIEW_FORM);
    }
}

static void page_closed(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    s->closed = true;
    s->ctl = VOICE_ABORT; // coupe l'écoute éventuelle
    if (s->touch_timer) lv_timer_delete(s->touch_timer);
    drop_pixels(s);
    if (!s->busy) heap_caps_free(s); // sinon la tâche libérera la session
}

void app_image_open(void)
{
    session_t *s = heap_caps_calloc(1, sizeof(*s), MALLOC_CAP_SPIRAM);
    if (!s) return;
    lv_obj_t *page = shell_open("IMAGE GENERATOR");
    if (!page) {
        heap_caps_free(s);
        return;
    }
    lv_obj_set_style_pad_all(page, 0, 0);
    lv_obj_set_style_pad_gap(page, 0, 0);
    lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(page, page_closed, LV_EVENT_DELETE, s);

    // Saisie.
    s->form = lv_obj_create(page);
    lv_obj_remove_style_all(s->form);
    lv_obj_set_size(s->form, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_all(s->form, 10, 0);
    lv_obj_set_style_pad_gap(s->form, 8, 0);
    lv_obj_set_flex_flow(s->form, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(s->form, LV_OBJ_FLAG_SCROLLABLE);

    s->prompt = lv_textarea_create(s->form);
    lv_obj_set_size(s->prompt, LV_PCT(100), 60);
    lv_textarea_set_max_length(s->prompt, sizeof(s->text) - 1);
    lv_textarea_set_placeholder_text(s->prompt, "Decris l'image (anglais conseille)");

    lv_obj_t *picks = lv_obj_create(s->form);
    lv_obj_remove_style_all(picks);
    lv_obj_set_size(picks, LV_PCT(100), 40);
    lv_obj_set_flex_flow(picks, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(picks, 8, 0);
    s->style_pick = lv_dropdown_create(picks);
    lv_dropdown_set_options(s->style_pick, "Aucun");
    lv_obj_set_size(s->style_pick, LV_PCT(48), 40);
    s->model_pick = lv_dropdown_create(picks);
    lv_dropdown_set_options(s->model_pick, "Modele par defaut");
    lv_obj_set_size(s->model_pick, LV_PCT(48), 40);
    for (lv_obj_t *pick = s->style_pick; pick; pick = pick == s->style_pick ? s->model_pick : NULL) {
        lv_obj_set_style_text_font(pick, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_font(lv_dropdown_get_list(pick), &lv_font_montserrat_14, 0);
    }

    lv_obj_t *row = lv_obj_create(s->form);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_PCT(100), 48);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(row, 10, 0);
    s->mic = ui_button(row, "Dicter", dictate_clicked, s);
    lv_obj_set_flex_grow(s->mic, 1);
    lv_obj_t *go = ui_button(row, "Generer", generate_clicked, s);
    lv_obj_set_flex_grow(go, 1);
    lv_obj_t *last = ui_button(row, "Derniere image", latest_clicked, s);
    lv_obj_set_flex_grow(last, 1);

    s->error = ui_label(s->form, "", COLOR_ERROR, &lv_font_montserrat_14);

    lv_obj_t *spacer = lv_obj_create(s->form);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_flex_grow(spacer, 1);

    lv_obj_t *keyboard = lv_keyboard_create(s->form);
    lv_obj_set_size(keyboard, LV_PCT(100), 180);
    lv_keyboard_set_textarea(keyboard, s->prompt);
    lv_obj_add_event_cb(keyboard, generate_clicked, LV_EVENT_READY, s);

    // Attente.
    s->working = lv_obj_create(page);
    lv_obj_remove_style_all(s->working);
    lv_obj_set_size(s->working, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_all(s->working, 20, 0);
    lv_obj_set_style_pad_gap(s->working, 20, 0);
    lv_obj_set_flex_flow(s->working, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s->working, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_remove_flag(s->working, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *spinner = lv_spinner_create(s->working);
    lv_obj_set_size(spinner, 70, 70);
    s->status = ui_label(s->working, "", COLOR_TEXT, &lv_font_montserrat_16);
    lv_obj_set_style_text_align(s->status, LV_TEXT_ALIGN_CENTER, 0);
    ui_button(s->working, "Annuler", cancel_clicked, s);
    lv_obj_add_flag(s->working, LV_OBJ_FLAG_HIDDEN);

    // Résultat : un toucher revient à la saisie.
    s->shown = lv_obj_create(page);
    lv_obj_remove_style_all(s->shown);
    lv_obj_set_size(s->shown, LV_PCT(100), LV_PCT(100));
    lv_obj_remove_flag(s->shown, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s->shown, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s->shown, image_tapped, LV_EVENT_CLICKED, s);
    s->image = lv_image_create(s->shown);
    lv_obj_remove_flag(s->image, LV_OBJ_FLAG_CLICKABLE);
    s->touch_timer = lv_timer_create(touch_tick, 33, s);
    lv_obj_add_flag(s->shown, LV_OBJ_FLAG_HIDDEN);

    start(s, JOB_OPTIONS);
}
