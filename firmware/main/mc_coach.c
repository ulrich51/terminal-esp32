#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "mc_adpcm.h"
#include "mc_client.h"
#include "mc_coach.h"
#include "sdkconfig.h"

#define REPLY_TIMEOUT_US (160 * 1000000LL) // réveil du modèle compris
#define SEND_TIMEOUT_US (20 * 1000000LL)
#define OUT_SIZE (160 * 1024)              // 15 s d'ADPCM, historique et trames
#define REPLY_SECONDS 60
#define REPLY_SAMPLES (REPLY_SECONDS * SVC_VOICE_RATE)
#define PREBUFFER (SVC_VOICE_RATE / 5)
#define MAX_BLOCK 1024                     // échantillons par bloc micro

static const char *TAG = "coach";

// Copie tronquée sans couper un caractère UTF-8.
static void copy_text(char *dst, size_t size, const char *src)
{
    size_t n = strlen(src);
    if (n >= size) {
        n = size - 1;
        while (n && (src[n] & 0xC0) == 0x80) n--;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void remember(mc_coach_history_t *h, bool user, const char *text)
{
    if (!text[0]) return;
    if (h->count == MC_COACH_HISTORY) {
        memmove(h->msg, h->msg + 1, sizeof(h->msg[0]) * --h->count);
    }
    h->msg[h->count].user = user;
    copy_text(h->msg[h->count].text, MC_COACH_TEXT, text);
    h->count++;
}

static char *request_json(const char *topic, const mc_coach_history_t *history, bool warm)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "topic", topic);
    if (warm) cJSON_AddTrueToObject(root, "warm");
    cJSON *list = cJSON_AddArrayToObject(root, "history");
    for (int i = 0; history && i < history->count; i++) {
        cJSON *item = cJSON_CreateObject();
        cJSON_AddStringToObject(item, "role", history->msg[i].user ? "user" : "assistant");
        cJSON_AddStringToObject(item, "content", history->msg[i].text);
        cJSON_AddItemToArray(list, item);
    }
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return text;
}

// Un échange avec le relais : tampon de montée (gardé pour un second essai) et
// analyse de la réponse au fil de l'eau.
typedef struct {
    int fd;
    bool connected;
    bool broken;        // la connexion ne sert plus
    // Montée.
    uint8_t *out;
    size_t out_len, out_sent;
    size_t head_len;    // en-têtes HTTP et JSON, avant la première trame
    mc_adpcm_t encoder;
    // Descente.
    char http[256];     // ligne d'état et en-têtes
    size_t http_len;
    bool body;          // en-têtes passés
    int status;
    uint8_t frame[5];
    size_t frame_got;
    size_t left;        // octets restants de la trame en cours
    char text[1024];
    size_t text_len;
    bool answered;      // une trame de réponse est arrivée
    bool done;          // D ou X reçu, ou connexion fermée
    bool failed;        // X reçu
    int pauses;         // pauses signalées
    int hint_pause;     // pause visée par le dernier conseil
    char hint;          // 'G', 'W' ou 0
    mc_adpcm_t decoder;
    int16_t *pcm;       // voix reçue
    size_t pcm_len, pcm_played;
    int64_t last_rx;
    int64_t committed;  // fin de phrase, pour la mesure
    char user[MC_COACH_TEXT];
    char reply[MC_COACH_TEXT];
    const mc_coach_io_t *io;
} link_t;

static void link_close(link_t *l)
{
    if (l->fd >= 0) close(l->fd);
    l->fd = -1;
    l->connected = false;
}

static void link_fail(link_t *l)
{
    l->broken = true;
    link_close(l);
}

// Lance la connexion sans attendre qu'elle aboutisse.
static void link_open(link_t *l)
{
    link_close(l);
    l->broken = false;
    l->out_sent = 0;
    l->http_len = l->frame_got = l->left = l->text_len = 0;
    l->body = false;
    l->status = 0;
    char port[8];
    snprintf(port, sizeof(port), "%d", CONFIG_MC_PORT);
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *address = NULL;
    if (getaddrinfo(CONFIG_MC_HOST, port, &hints, &address) != 0 || !address) {
        l->broken = true;
        return;
    }
    l->fd = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
    if (l->fd >= 0) {
        int one = 1;
        setsockopt(l->fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        fcntl(l->fd, F_SETFL, fcntl(l->fd, F_GETFL, 0) | O_NONBLOCK);
        if (connect(l->fd, address->ai_addr, address->ai_addrlen) != 0 && errno != EINPROGRESS) {
            link_fail(l);
        }
    } else {
        l->broken = true;
    }
    freeaddrinfo(address);
}

// Attend que la connexion soit lisible ou inscriptible.
static bool ready(link_t *l, bool writing, int wait_ms)
{
    fd_set set;
    FD_ZERO(&set);
    FD_SET(l->fd, &set);
    struct timeval timeout = { .tv_sec = wait_ms / 1000, .tv_usec = wait_ms % 1000 * 1000 };
    return select(l->fd + 1, writing ? NULL : &set, writing ? &set : NULL, NULL, &timeout) > 0;
}

// Envoie ce qui peut l'être tout de suite.
static void link_send(link_t *l)
{
    if (l->broken || l->fd < 0) return;
    if (!l->connected) {
        if (!ready(l, true, 0)) return;
        int error = 0;
        socklen_t size = sizeof(error);
        getsockopt(l->fd, SOL_SOCKET, SO_ERROR, &error, &size);
        if (error) {
            ESP_LOGW(TAG, "Connexion refusee : %d", error);
            link_fail(l);
            return;
        }
        l->connected = true;
    }
    while (l->out_sent < l->out_len) {
        int n = send(l->fd, l->out + l->out_sent, l->out_len - l->out_sent, MSG_DONTWAIT);
        if (n > 0) {
            l->out_sent += n;
        } else {
            if (errno != EAGAIN && errno != EWOULDBLOCK) l->broken = true; // la réponse reste lisible
            return;
        }
    }
}

static void append(link_t *l, const void *data, size_t len)
{
    if (l->out_len + len > OUT_SIZE) return;
    memcpy(l->out + l->out_len, data, len);
    l->out_len += len;
}

static void append_frame(link_t *l, char kind, const void *data, uint32_t len)
{
    uint8_t head[5] = { kind };
    memcpy(head + 1, &len, sizeof(len)); // ESP32 : little-endian
    if (l->out_len + sizeof(head) + len > OUT_SIZE) return;
    append(l, head, sizeof(head));
    if (len) append(l, data, len);
}

static void frame_complete(link_t *l)
{
    char kind = l->frame[0];
    l->text[l->text_len] = '\0';
    if (kind == 'G' || kind == 'W') {
        l->hint = kind;
        l->hint_pause = (uint8_t)l->text[0];
        return;
    }
    l->answered = true;
    if (kind == 'U') {
        copy_text(l->user, sizeof(l->user), l->text);
    } else if (kind == 'S') {
        size_t used = strlen(l->reply);
        if (used && used + 1 < sizeof(l->reply)) {
            l->reply[used++] = ' ';
            l->reply[used] = '\0';
        }
        copy_text(l->reply + used, sizeof(l->reply) - used, l->text);
        if (l->io->sentence) l->io->sentence(l->io->ctx, l->text);
    } else if (kind == 'D') {
        l->done = true;
    } else if (kind == 'X') {
        ESP_LOGW(TAG, "Relais : %s", l->text);
        l->done = l->failed = true;
    }
}

static void parse(link_t *l, const uint8_t *data, size_t len)
{
    size_t i = 0;
    while (!l->body && i < len) {
        if (l->http_len == sizeof(l->http) - 1) { // en-têtes longs : seule la fin compte
            memmove(l->http + 32, l->http + l->http_len - 4, 4);
            l->http_len = 36;
        }
        l->http[l->http_len++] = data[i++];
        l->http[l->http_len] = '\0';
        if (!l->status && strchr(l->http, '\n')) {
            const char *space = strchr(l->http, ' ');
            l->status = space ? atoi(space + 1) : -1;
        }
        if (l->http_len >= 4 && !memcmp(l->http + l->http_len - 4, "\r\n\r\n", 4)) l->body = true;
    }
    if (l->status && l->status != 200) {
        l->done = l->failed = true;
        return;
    }
    while (i < len && !l->done) {
        if (l->frame_got < sizeof(l->frame)) {
            l->frame[l->frame_got++] = data[i++];
            if (l->frame_got < sizeof(l->frame)) continue;
            uint32_t size;
            memcpy(&size, l->frame + 1, sizeof(size));
            l->left = size;
            l->text_len = 0;
        } else if (l->frame[0] == 'A') {
            int16_t two[2];
            mc_adpcm_decode(&l->decoder, data[i++], two);
            if (l->pcm_len + 2 <= REPLY_SAMPLES) {
                l->pcm[l->pcm_len++] = two[0];
                l->pcm[l->pcm_len++] = two[1];
            }
            l->answered = true;
            l->left--;
        } else {
            if (l->text_len + 1 < sizeof(l->text)) l->text[l->text_len++] = data[i];
            i++;
            l->left--;
        }
        if (l->frame_got == sizeof(l->frame) && !l->left) {
            if (l->frame[0] != 'A') frame_complete(l);
            l->frame_got = 0;
        }
    }
}

// Lit ce qui est arrivé, sans attendre.
static void link_receive(link_t *l)
{
    uint8_t block[1024];
    while (l->fd >= 0 && l->connected && !l->done) {
        int n = recv(l->fd, block, sizeof(block), MSG_DONTWAIT);
        if (n > 0) {
            l->last_rx = esp_timer_get_time();
            parse(l, block, n);
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            return;
        } else {
            link_fail(l);
        }
    }
}

static void link_pump(link_t *l)
{
    link_send(l);
    link_receive(l);
}

static void heard_block(void *ctx, const int16_t *mono, size_t frames)
{
    link_t *l = ctx;
    static uint8_t coded[MAX_BLOCK / 2];
    if (frames > MAX_BLOCK) frames = MAX_BLOCK;
    mc_adpcm_encode(&l->encoder, mono, frames, coded);
    append_frame(l, 'A', coded, frames / 2);
    link_pump(l);
}

static void heard_pause(void *ctx, bool paused)
{
    link_t *l = ctx;
    if (paused) l->pauses++;
    l->hint = 0;
    append_frame(l, paused ? 'P' : 'R', NULL, 0);
    link_pump(l);
}

static char heard_hint(void *ctx)
{
    link_t *l = ctx;
    link_pump(l);
    return l->hint && l->hint_pause == (l->pauses & 255) ? l->hint : 0;
}

// Ne garde que l'audio et la fin de phrase : un second essai ne doit pas
// relancer un calcul à chaque pause.
static void keep_audio_only(link_t *l)
{
    size_t from = l->head_len, to = l->head_len;
    while (from + 5 <= l->out_len) {
        uint32_t size;
        memcpy(&size, l->out + from + 1, sizeof(size));
        size_t whole = 5 + size;
        if (l->out[from] == 'A' || l->out[from] == 'E') {
            memmove(l->out + to, l->out + from, whole);
            to += whole;
        }
        from += whole;
    }
    l->out_len = to;
}

static bool begin(link_t *l, const mc_coach_history_t *history, bool warm)
{
    char *json = request_json(l->io->topic, history, warm);
    if (!json) return false;
    char head[384];
    int n = snprintf(head, sizeof(head),
                     "POST /api/kiosk/coach/stream HTTP/1.1\r\nHost: %s:%d\r\nCookie: %s\r\n"
                     "Content-Type: application/octet-stream\r\nConnection: close\r\n\r\n",
                     CONFIG_MC_HOST, CONFIG_MC_PORT, mc_session_cookie());
    bool ok = n > 0 && n < (int)sizeof(head);
    if (ok) {
        uint32_t size = strlen(json);
        append(l, head, n);
        append(l, &size, sizeof(size));
        append(l, json, size);
        l->head_len = l->out_len;
        link_open(l);
    }
    cJSON_free(json);
    return ok;
}

// Envoie tout et attend le début de la voix (ou la fin de la réponse). Un
// second essai si la connexion casse avant la moindre réponse.
static bool await_voice(link_t *l)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        if (attempt || l->broken || l->fd < 0) {
            if (l->answered || (l->status && l->status != 200)) break;
            ESP_LOGW(TAG, "Connexion perdue, nouvel essai");
            keep_audio_only(l);
            link_open(l);
        }
        l->last_rx = esp_timer_get_time();
        while (!*l->io->closed) {
            link_pump(l);
            if (l->done || l->pcm_len >= PREBUFFER) return true;
            if (l->fd < 0 || (l->broken && !l->connected)) break;
            bool sending = l->out_sent < l->out_len && !l->broken;
            int64_t idle = esp_timer_get_time() - l->last_rx;
            if (idle > (sending ? SEND_TIMEOUT_US : REPLY_TIMEOUT_US)) {
                link_fail(l);
                break;
            }
            size_t before = l->out_sent;
            ready(l, sending, 20);
            link_send(l);
            if (l->out_sent != before) l->last_rx = esp_timer_get_time();
        }
        if (*l->io->closed) return false;
    }
    return l->pcm_len > 0;
}

// Source de la lecture : la voix reçue, du silence tant que la suite se fait
// attendre.
static int next_block(void *ctx, int16_t *mono, size_t frames)
{
    link_t *l = ctx;
    link_pump(l);
    bool ended = l->done || l->fd < 0;
    if (!ended && esp_timer_get_time() - l->last_rx > REPLY_TIMEOUT_US) {
        link_fail(l);
        ended = true;
    }
    size_t available = l->pcm_len - l->pcm_played;
    if (available < frames && !ended) return 0;
    if (!available) return -1;
    if (available > frames) available = frames;
    memcpy(mono, l->pcm + l->pcm_played, available * sizeof(int16_t));
    l->pcm_played += available;
    return available;
}

static const char *failure(const link_t *l)
{
    if (l->status == 401) return "Session expiree, reessayez dans un instant";
    if (l->status == 404) return "Relais absent sur Mission Control";
    if (l->failed) return "English Coach indisponible";
    return "Mission Control injoignable";
}

static void phase(const mc_coach_io_t *io, mc_coach_phase_t p)
{
    if (io->phase) io->phase(io->ctx, p);
}

static esp_err_t exchange(link_t *l, mc_coach_history_t *history, bool *spoke, const char **error)
{
    const mc_coach_io_t *io = l->io;
    if (!begin(l, history, false)) return ESP_ERR_NO_MEM;
    if (io->listen) {
        const voice_sink_t sink = {
            .block = heard_block, .pause = heard_pause, .hint = heard_hint, .ctx = l,
        };
        phase(io, MC_COACH_LISTENING);
        int heard = svc_audio_voice_listen(&sink, io->ctl);
        if (heard < 0) {
            *error = "Micro indisponible";
            return ESP_FAIL;
        }
        if (!heard || *io->closed) {
            append_frame(l, 'C', NULL, 0);
            link_pump(l);
            return ESP_OK;
        }
    }
    append_frame(l, 'E', NULL, 0);
    l->committed = esp_timer_get_time();
    l->hint = 0;
    phase(io, MC_COACH_THINKING);

    if (!await_voice(l) && !l->done) {
        if (*io->closed) return ESP_OK;
        *error = failure(l);
        return ESP_FAIL;
    }
    if (l->pcm_len) {
        ESP_LOGI(TAG, "Voix %d ms apres la fin de phrase, envoi %u o",
                 (int)((esp_timer_get_time() - l->committed) / 1000), (unsigned)l->out_len);
        *io->ctl = VOICE_GO;
        if (*io->closed) return ESP_OK;
        phase(io, MC_COACH_SPEAKING);
        if (!svc_audio_voice_stream(next_block, l, io->ctl)) {
            *error = "Haut-parleur indisponible";
            return ESP_FAIL;
        }
        *spoke = true;
        ESP_LOGI(TAG, "Reponse jouee : %u ms de voix", (unsigned)(l->pcm_len / (SVC_VOICE_RATE / 1000)));
    }
    remember(history, true, l->user);
    remember(history, false, l->reply);
    if (!*spoke && (l->failed || !l->done) && !*io->closed) {
        *error = failure(l);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static link_t *link_new(const mc_coach_io_t *io)
{
    link_t *l = heap_caps_calloc(1, sizeof(*l), MALLOC_CAP_SPIRAM);
    if (!l) return NULL;
    l->fd = -1;
    l->io = io;
    l->out = heap_caps_malloc(OUT_SIZE, MALLOC_CAP_SPIRAM);
    l->pcm = heap_caps_malloc(REPLY_SAMPLES * sizeof(int16_t), MALLOC_CAP_SPIRAM);
    if (!l->out || !l->pcm) {
        heap_caps_free(l->out);
        heap_caps_free(l->pcm);
        heap_caps_free(l);
        return NULL;
    }
    return l;
}

static void link_free(link_t *l)
{
    link_close(l);
    heap_caps_free(l->out);
    heap_caps_free(l->pcm);
    heap_caps_free(l);
}

esp_err_t mc_coach_turn(const mc_coach_io_t *io, mc_coach_history_t *history,
                        bool *spoke, const char **error)
{
    *spoke = false;
    *error = "Mission Control injoignable";
    if (!mc_session_cookie()[0]) {
        *error = "Pas encore connecte a Mission Control";
        return ESP_ERR_INVALID_STATE;
    }
    link_t *l = link_new(io);
    if (!l) {
        *error = "Memoire insuffisante";
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = exchange(l, history, spoke, error);
    link_free(l);
    if (err != ESP_OK) ESP_LOGW(TAG, "Echec : %s (%s)", *error, esp_err_to_name(err));
    return err;
}

static volatile bool s_warming;

// Requête sans audio : le relais réveille le modèle et répond aussitôt.
static void warm_task(void *arg)
{
    static const volatile bool never = false;
    static const mc_coach_io_t io = { .topic = "Free talk", .closed = &never };
    link_t *l = link_new(&io);
    if (l && begin(l, NULL, true)) {
        l->last_rx = esp_timer_get_time();
        while (!l->done && l->fd >= 0 && esp_timer_get_time() - l->last_rx < SEND_TIMEOUT_US) {
            link_pump(l);
            if (l->broken && !l->connected) break;
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    if (l) link_free(l);
    s_warming = false;
    vTaskDelete(NULL);
}

void mc_coach_warm(void)
{
    if (s_warming || !mc_session_cookie()[0]) return;
    s_warming = true;
    if (xTaskCreate(warm_task, "coach_warm", 6144, NULL, 3, NULL) != pdPASS) s_warming = false;
}
