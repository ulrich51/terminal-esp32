#include <stdio.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "app_info.h"
#include "app_shell.h"
#include "mc_info.h"
#include "ui_theme.h"

#define MAX_CITIES 12
#define PICK_LEN 400

typedef enum { INFO_NEWS, INFO_LLMFIT, INFO_AISYSTEM } info_kind_t;

typedef struct {
    info_kind_t kind;
    lv_obj_t *pick;   // liste des villes (actualités)
    lv_obj_t *header; // résumé du matériel (llmfit), zone défilante à gauche du bouton
    lv_obj_t *body;   // zone défilante
    lv_obj_t *text;   // texte de la ville affichée (actualités)
    lv_obj_t *status;
    int cities;
    char *blob[MAX_CITIES];
    // Partagé avec la tâche : lu et écrit sous le verrou LVGL seulement.
    bool closed, busy;
} session_t;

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

static void free_blobs(session_t *s)
{
    for (int i = 0; i < MAX_CITIES; i++) {
        heap_caps_free(s->blob[i]);
        s->blob[i] = NULL;
    }
    s->cities = 0;
}

static void free_session(session_t *s)
{
    free_blobs(s);
    heap_caps_free(s);
}

// Texte d'affichage : guillemets et tirets typographiques ramenés à l'ASCII,
// puis accents retirés (les polices intégrées ne les ont pas).
static void plain(char *dst, size_t size, const char *src)
{
    char tmp[512];
    size_t n = 0;
    while (*src && n + 4 < sizeof(tmp)) {
        const unsigned char *u = (const unsigned char *)src;
        if (u[0] == 0xE2 && u[1] == 0x80 && u[2]) {
            const char *rep = NULL;
            switch (u[2]) {
            case 0x98: case 0x99: rep = "'"; break;
            case 0x9C: case 0x9D: rep = "\""; break;
            case 0x90: case 0x91: case 0x92: case 0x93: case 0x94: rep = "-"; break;
            case 0xA6: rep = "..."; break;
            }
            if (rep) {
                n += snprintf(tmp + n, sizeof(tmp) - n, "%s", rep);
                src += 3;
                continue;
            }
        }
        tmp[n++] = *src++;
    }
    tmp[n] = '\0';
    ui_ascii(dst, size, tmp);
}

static void set_status(session_t *s, const char *text, bool error)
{
    lv_label_set_text(s->status, text);
    if (text[0]) lv_obj_remove_flag(s->status, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(s->status, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_text_color(s->status, error ? COLOR_ERROR : COLOR_DORMANT, 0);
}

// ---------- WORLDWIDE NEWS ----------

static void news_load(session_t *s)
{
    cJSON *json = mc_info_get("/api/kiosk/worldnews");
    char *blob[MAX_CITIES] = { 0 };
    char picks[PICK_LEN] = "";
    int count = 0;
    if (json) {
        const cJSON *city;
        cJSON_ArrayForEach(city, cJSON_GetObjectItem(json, "cities")) {
            if (count >= MAX_CITIES) break;
            const cJSON *label = cJSON_GetObjectItem(city, "label");
            const cJSON *items = cJSON_GetObjectItem(city, "items");
            if (!cJSON_IsString(label) || cJSON_GetArraySize(items) == 0) continue;
            blob[count] = heap_caps_calloc(1, 2400, MALLOC_CAP_SPIRAM);
            if (!blob[count]) break;
            size_t used = 0;
            const cJSON *item;
            cJSON_ArrayForEach(item, items) {
                const cJSON *t = cJSON_GetObjectItem(item, "t"), *src = cJSON_GetObjectItem(item, "s");
                if (!cJSON_IsString(t)) continue;
                char title[200], source[48];
                plain(title, sizeof(title), t->valuestring);
                plain(source, sizeof(source), cJSON_IsString(src) ? src->valuestring : "");
                int n = snprintf(blob[count] + used, 2400 - used, "- %s%s%s\n\n", title, source[0] ? "\n    " : "", source);
                if (n < 0 || used + (size_t)n >= 2400) break;
                used += n;
            }
            char name[32];
            plain(name, sizeof(name), label->valuestring);
            size_t len = strlen(picks);
            snprintf(picks + len, sizeof(picks) - len, "%s%s", count ? "\n" : "", name);
            count++;
        }
        cJSON_Delete(json);
    }
    if (!ui_lock(s)) {
        for (int i = 0; i < count; i++) heap_caps_free(blob[i]);
        return;
    }
    if (count == 0) {
        set_status(s, json ? "Aucun titre disponible" : "Mission Control inaccessible", true);
        for (int i = 0; i < MAX_CITIES; i++) heap_caps_free(blob[i]);
    } else {
        free_blobs(s);
        memcpy(s->blob, blob, sizeof(blob));
        s->cities = count;
        lv_dropdown_set_options(s->pick, picks);
        lv_dropdown_set_selected(s->pick, 0);
        lv_label_set_text(s->text, s->blob[0]);
        lv_obj_scroll_to_y(s->body, 0, LV_ANIM_OFF);
        set_status(s, "", false);
    }
    bsp_display_unlock();
}

static void city_changed(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    int i = lv_dropdown_get_selected(s->pick);
    if (i >= 0 && i < s->cities && s->blob[i]) {
        lv_label_set_text(s->text, s->blob[i]);
        lv_obj_scroll_to_y(s->body, 0, LV_ANIM_OFF);
    }
}

// ---------- LLMFIT ----------

static lv_color_t fit_color(const char *fit)
{
    if (!strcmp(fit, "Perfect")) return COLOR_ACTIF;
    if (!strcmp(fit, "Good")) return COLOR_CYAN;
    if (!strcmp(fit, "Marginal")) return COLOR_RALENTI;
    return COLOR_DORMANT;
}

static const char *text_of(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItem(obj, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static double num_of(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItem(obj, key);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

static void llmfit_load(session_t *s)
{
    cJSON *json = mc_info_get("/api/kiosk/llmfit");
    if (!ui_lock(s)) {
        cJSON_Delete(json);
        return;
    }
    const cJSON *models = json ? cJSON_GetObjectItem(json, "models") : NULL;
    if (!cJSON_GetArraySize(models)) {
        set_status(s, json ? "llmfit ne repond pas sur AI-Tower" : "Mission Control inaccessible", true);
        cJSON_Delete(json);
        bsp_display_unlock();
        return;
    }
    const cJSON *sys = cJSON_GetObjectItem(json, "system");
    char gpu[64], header[200];
    plain(gpu, sizeof(gpu), text_of(sys, "gpu"));
    snprintf(header, sizeof(header), "%dx %s - VRAM %.0f Go - RAM %.0f Go - %s\n%d modeles analyses",
             (int)num_of(sys, "gpu_count"), gpu, num_of(sys, "vram"), num_of(sys, "ram"),
             text_of(sys, "backend"), (int)num_of(json, "total"));
    lv_label_set_text(s->header, header);
    {   // La rangée du haut épouse le texte (entre 40 et 76 px) : plus de vide avant la ligne.
        lv_obj_t *top = lv_obj_get_parent(lv_obj_get_parent(s->header));
        lv_obj_update_layout(top);
        int h = lv_obj_get_height(s->header) + 2;
        lv_obj_set_height(top, h < 40 ? 40 : (h > 76 ? 76 : h));
    }

    lv_obj_clean(s->body);
    int rank = 1;
    const cJSON *m;
    cJSON_ArrayForEach(m, models) {
        char name[96], line[160], mode[24];
        plain(name, sizeof(name), text_of(m, "n"));
        plain(mode, sizeof(mode), text_of(m, "mode"));
        char title[110];
        snprintf(title, sizeof(title), "%d. %s", rank++, name);
        lv_obj_t *label = ui_label(s->body, title, COLOR_TEXT, &lv_font_montserrat_14);
        lv_obj_set_style_pad_top(label, 8, 0);
        snprintf(line, sizeof(line), "%s  %s  %.0f tok/s  %.1f Go  %s  %s  score %.0f", text_of(m, "p"),
                 text_of(m, "q"), num_of(m, "tps"), num_of(m, "mem"), mode, text_of(m, "fit"), num_of(m, "score"));
        ui_label(s->body, line, fit_color(text_of(m, "fit")), &lv_font_montserrat_14);
    }
    set_status(s, "", false);
    cJSON_Delete(json);
    bsp_display_unlock();
}

// ---------- AI SYSTEM ----------

static void fmt_bps(char *dst, size_t size, double bps)
{
    if (bps >= 1e6) snprintf(dst, size, "%.1f Mo/s", bps / 1e6);
    else if (bps >= 1e3) snprintf(dst, size, "%.0f Ko/s", bps / 1e3);
    else snprintf(dst, size, "%.0f o/s", bps);
}

static lv_color_t load_color(double percent)
{
    return percent >= 90 ? COLOR_ERROR : (percent >= 70 ? COLOR_RALENTI : COLOR_ACTIF);
}

static void add_row(session_t *s, const char *title, const char *detail, lv_color_t color)
{
    lv_obj_t *label = ui_label(s->body, title, COLOR_TEXT, &lv_font_montserrat_14);
    lv_obj_set_style_pad_top(label, 8, 0);
    ui_label(s->body, detail, color, &lv_font_montserrat_14);
}

static void add_gpu(session_t *s, const cJSON *g)
{
    char name[40], model[48], line[160];
    plain(name, sizeof(name), text_of(g, "name"));
    if (cJSON_IsTrue(cJSON_GetObjectItem(g, "absent"))) {
        add_row(s, name, "absent", COLOR_DORMANT);
        return;
    }
    plain(model, sizeof(model), text_of(g, "model"));
    snprintf(line, sizeof(line), "%s  %.0f%%  VRAM %.1f/%.0f Go  %.0f C  %.0f W", model, num_of(g, "busy"),
             num_of(g, "vram"), num_of(g, "vram_total"), num_of(g, "temp"), num_of(g, "power"));
    add_row(s, name, line, load_color(num_of(g, "busy")));
}

static void aisystem_load(session_t *s)
{
    cJSON *json = mc_info_get("/api/kiosk/aisystem");
    if (!ui_lock(s)) {
        cJSON_Delete(json);
        return;
    }
    const cJSON *machine = json ? cJSON_GetObjectItem(json, "machine") : NULL;
    if (!machine) {
        set_status(s, json ? "Mesures AI-Tower indisponibles" : "Mission Control inaccessible", true);
        cJSON_Delete(json);
        bsp_display_unlock();
        return;
    }
    char header[160];
    const char *state = text_of(machine, "state");
    snprintf(header, sizeof(header), "Etat machine : %s\nCPU %.0f%%  %.0f C  charge %.2f\nUptime %s", state,
             num_of(machine, "cpu"), num_of(machine, "temp"), num_of(machine, "load"), text_of(machine, "uptime"));
    lv_label_set_text(s->header, header);
    lv_obj_set_style_text_color(s->header, strcmp(state, "OK") ? (strcmp(state, "ATTENTION") ? COLOR_ERROR : COLOR_RALENTI) : COLOR_ACTIF, 0);
    {
        lv_obj_t *top = lv_obj_get_parent(lv_obj_get_parent(s->header));
        lv_obj_update_layout(top);
        int h = lv_obj_get_height(s->header) + 2;
        lv_obj_set_height(top, h < 40 ? 40 : (h > 76 ? 76 : h));
    }

    lv_obj_clean(s->body);
    add_gpu(s, cJSON_GetObjectItem(json, "egpu1"));
    add_gpu(s, cJSON_GetObjectItem(json, "egpu2"));
    char line[120];
    const cJSON *ram = cJSON_GetObjectItem(json, "ram"), *disk = cJSON_GetObjectItem(json, "disk");
    const cJSON *net = cJSON_GetObjectItem(json, "net");
    snprintf(line, sizeof(line), "%.0f%%  %.1f / %.0f Go", num_of(ram, "percent"), num_of(ram, "used"), num_of(ram, "total"));
    add_row(s, "RAM", line, load_color(num_of(ram, "percent")));
    snprintf(line, sizeof(line), "%.0f%%  %.0f / %.0f Go", num_of(disk, "percent"), num_of(disk, "used"), num_of(disk, "total"));
    add_row(s, "Disque", line, load_color(num_of(disk, "percent")));
    char down[24], up[24];
    fmt_bps(down, sizeof(down), num_of(net, "down"));
    fmt_bps(up, sizeof(up), num_of(net, "up"));
    snprintf(line, sizeof(line), "Recu %s  Envoye %s", down, up);
    add_row(s, "Reseau", line, COLOR_CYAN);
    set_status(s, "", false);
    cJSON_Delete(json);
    bsp_display_unlock();
}

// ---------- commun ----------

static void info_task(void *arg)
{
    session_t *s = arg;
    if (s->kind == INFO_NEWS) news_load(s);
    else if (s->kind == INFO_AISYSTEM) aisystem_load(s);
    else llmfit_load(s);
    bsp_display_lock(0);
    s->busy = false;
    bool orphan = s->closed;
    bsp_display_unlock();
    if (orphan) free_session(s); // la page a été fermée pendant le chargement
    vTaskDelete(NULL);
}

static void refresh(session_t *s)
{
    if (s->busy) return;
    s->busy = true;
    set_status(s, "Chargement...", false);
    if (xTaskCreate(info_task, "info", 8192, s, 4, NULL) != pdPASS) {
        s->busy = false;
        set_status(s, "Memoire insuffisante", true);
    }
}

static void refresh_clicked(lv_event_t *e)
{
    refresh(lv_event_get_user_data(e));
}

static void page_closed(lv_event_t *e)
{
    session_t *s = lv_event_get_user_data(e);
    s->closed = true;
    if (!s->busy) free_session(s); // sinon la tâche libérera la session
}

static void open_page(info_kind_t kind, const char *title)
{
    session_t *s = heap_caps_calloc(1, sizeof(*s), MALLOC_CAP_SPIRAM);
    if (!s) return;
    s->kind = kind;
    lv_obj_t *page = shell_open(title);
    if (!page) {
        heap_caps_free(s);
        return;
    }
    lv_obj_set_style_pad_all(page, 10, 0);
    lv_obj_set_style_pad_top(page, 2, 0); // bouton collé en haut
    lv_obj_set_style_pad_gap(page, 4, 0);
    lv_obj_remove_flag(page, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(page, page_closed, LV_EVENT_DELETE, s);

    lv_obj_t *top = lv_obj_create(page);
    lv_obj_remove_style_all(top);
    lv_obj_set_size(top, LV_PCT(100), 44);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_gap(top, 8, 0);
    lv_obj_remove_flag(top, LV_OBJ_FLAG_SCROLLABLE);
    if (kind == INFO_NEWS) {
        s->pick = lv_dropdown_create(top);
        lv_dropdown_set_options(s->pick, "Chargement...");
        lv_obj_set_height(s->pick, 40);
        lv_obj_set_flex_grow(s->pick, 1); // même gabarit que le détail llmfit
        lv_obj_set_style_text_font(s->pick, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_font(lv_dropdown_get_list(s->pick), &lv_font_montserrat_14, 0);
        lv_obj_add_event_cb(s->pick, city_changed, LV_EVENT_VALUE_CHANGED, s);
    } else {
        // Détail du matériel à gauche du bouton, défilable au doigt.
        lv_obj_set_height(top, 76);
        lv_obj_t *box = lv_obj_create(top);
        lv_obj_remove_style_all(box);
        lv_obj_set_height(box, LV_PCT(100));
        lv_obj_set_flex_grow(box, 1);
        lv_obj_add_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_scroll_dir(box, LV_DIR_VER);
        s->header = ui_label(box, "", COLOR_CYAN, &lv_font_montserrat_14);
    }
    lv_obj_t *again = ui_button(top, "Actualiser", refresh_clicked, s);
    lv_obj_set_size(again, 130, 40);

    // Fine ligne de séparation, même couleur que le bouton.
    lv_obj_t *line = lv_obj_create(page);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, LV_PCT(100), 1);
    lv_obj_set_style_bg_color(line, COLOR_CYAN, 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);

    s->status = ui_label(page, "", COLOR_DORMANT, &lv_font_montserrat_14);
    lv_obj_add_flag(s->status, LV_OBJ_FLAG_HIDDEN);

    s->body = lv_obj_create(page);
    lv_obj_remove_style_all(s->body);
    lv_obj_set_width(s->body, LV_PCT(100));
    lv_obj_set_flex_grow(s->body, 1);
    lv_obj_set_flex_flow(s->body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(s->body, 2, 0);
    lv_obj_add_flag(s->body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(s->body, LV_DIR_VER);
    if (kind == INFO_NEWS) s->text = ui_label(s->body, "", COLOR_TEXT, &lv_font_montserrat_14);

    refresh(s);
}

void app_news_open(void)
{
    open_page(INFO_NEWS, "WORLDWIDE NEWS");
}

void app_llmfit_open(void)
{
    open_page(INFO_LLMFIT, "LLMFIT");
}

void app_aisystem_open(void)
{
    open_page(INFO_AISYSTEM, "AI SYSTEM");
}
