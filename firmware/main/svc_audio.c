#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "bsp/esp-bsp.h"
#include "esp_codec_dev.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "svc_audio.h"
#include "svc_settings.h"

#define SAMPLE_RATE 16000
#define CHANNELS 2
#define TEST_SECONDS 4
#define TEST_BYTES (SAMPLE_RATE * CHANNELS * sizeof(int16_t) * TEST_SECONDS)
#define CHUNK 4096
// Gain micro au volume 100 ; l'ES7210 monte jusqu'à environ 37 dB.
#define MIC_GAIN_MAX_DB 36.0f

// Conversation : gain micro fixe et détection de fin de parole, par blocs de
// CHUNK octets stéréo (64 ms).
#define VOICE_GAIN_DB 30.0f
#define VOICE_MAX_SECONDS 15
#define VOICE_FRAMES (CHUNK / (CHANNELS * sizeof(int16_t)))
#define VOICE_SKIP_CHUNKS 4     // clic du doigt
#define VOICE_START_CHUNKS 3    // parole confirmée
#define VOICE_PAUSE_CHUNKS 5    // 0,3 s : le relais prépare déjà la réponse
#define VOICE_RESUME_CHUNKS 2   // la parole reprend pour de bon
#define VOICE_SILENCE_CHUNKS 25 // 1,6 s de silence : fin de phrase
#define VOICE_OPEN_CHUNKS 47    // 3 s si la phrase reste en suspens
#define VOICE_WAIT_CHUNKS 125   // 8 s sans parole : abandon
#define VOICE_MIN_RMS 150.0f
#define VOICE_MAX_FLOOR 1500.0f
#define VOICE_MAX_GAIN 8.0f
#define VOICE_PEAK 30000.0f

static const char *TAG = "audio";
static esp_codec_dev_handle_t s_speaker;
static esp_codec_dev_handle_t s_mic;
static volatile audio_state_t s_state;
static int s_peak;
static int s_gain_x10 = 10;
static volatile int s_volume; // volume demandé, appliqué par la tâche audio
static volatile bool s_stop;
static volatile int s_level;
static portMUX_TYPE s_claim_lock = portMUX_INITIALIZER_UNLOCKED;

static const esp_codec_dev_sample_info_t FMT = {
    .sample_rate = SAMPLE_RATE, .channel = CHANNELS, .bits_per_sample = 16,
};

// « Au clair de la lune » (domaine public) : fréquence en Hz, durée en noires.
typedef struct { uint16_t hz; uint8_t beats; } note_t;
static const note_t MELODY[] = {
    {523,1},{523,1},{523,1},{587,1},{659,2},{587,2},{523,1},{659,1},{587,1},{587,1},{523,4},
    {523,1},{523,1},{523,1},{587,1},{659,2},{587,2},{523,1},{659,1},{587,1},{587,1},{523,4},
    {587,1},{587,1},{587,1},{587,1},{440,2},{440,2},{587,1},{523,1},{494,1},{440,1},{392,4},
    {523,1},{523,1},{523,1},{587,1},{659,2},{587,2},{523,1},{659,1},{587,1},{587,1},{523,4},
};
#define BEAT_SAMPLES (SAMPLE_RATE * 32 / 100)

static bool codecs_ready(void)
{
    if (!s_speaker) s_speaker = bsp_audio_codec_speaker_init();
    if (!s_mic) s_mic = bsp_audio_codec_microphone_init();
    return s_speaker && s_mic;
}

// Ouvre le haut-parleur et allume l'amplificateur (expandeur TCA9554).
static bool speaker_start(void)
{
    int err = esp_codec_dev_open(s_speaker, (esp_codec_dev_sample_info_t *)&FMT);
    if (err != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Ouverture haut-parleur : %d", err);
        return false;
    }
    esp_err_t pa = bsp_audio_poweramp_enable(true);
    int applied = s_volume;
    int vol = esp_codec_dev_set_out_vol(s_speaker, applied);
    ESP_LOGI(TAG, "Haut-parleur : volume %d (%d), ampli %s", applied, vol, esp_err_to_name(pa));
    vTaskDelay(pdMS_TO_TICKS(60)); // temps d'allumage de l'ampli
    return true;
}

static void speaker_stop(void)
{
    vTaskDelay(pdMS_TO_TICKS(200)); // vide le DMA avant de couper l'ampli
    bsp_audio_poweramp_enable(false);
    esp_codec_dev_close(s_speaker);
}

// Écrit le tampon par blocs en suivant les changements de volume.
static bool play(uint8_t *data, size_t len)
{
    static int applied = -1;
    for (size_t off = 0; off < len && !s_stop; off += CHUNK) {
        int n = len - off < CHUNK ? len - off : CHUNK;
        if (applied != s_volume) {
            applied = s_volume;
            esp_codec_dev_set_out_vol(s_speaker, applied);
        }
        if (esp_codec_dev_write(s_speaker, data + off, n) != ESP_CODEC_DEV_OK) return false;
    }
    return true;
}

// Prépare l'enregistrement pour la réécoute : mélange des deux micros,
// retrait de la composante continue et amplification jusqu'à un niveau
// audible. Le niveau de référence ignore les 0,5 % d'échantillons les plus
// forts (clic du doigt sur l'écran).
static void prepare_playback(int16_t *samples, size_t frames)
{
    int64_t sum[CHANNELS] = {0};
    int peak[CHANNELS] = {0};
    for (size_t i = 0; i < frames; i++) {
        for (int c = 0; c < CHANNELS; c++) {
            int v = samples[i * CHANNELS + c];
            sum[c] += v;
            if (abs(v) > peak[c]) peak[c] = abs(v);
        }
    }
    int dc[CHANNELS] = { sum[0] / (int64_t)frames, sum[1] / (int64_t)frames };

    static uint32_t histogram[256];
    memset(histogram, 0, sizeof(histogram));
    for (size_t i = 0; i < frames; i++) {
        int v = (samples[i * 2] - dc[0] + samples[i * 2 + 1] - dc[1]) / 2;
        int a = abs(v) >> 7;
        histogram[a > 255 ? 255 : a]++;
    }
    uint32_t above = 0;
    int bin = 255;
    while (bin > 0 && above + histogram[bin] <= frames / 200) above += histogram[bin--];
    float gain = 24000.0f / ((bin + 1) << 7);
    gain = gain < 1.0f ? 1.0f : gain > 16.0f ? 16.0f : gain;
    s_gain_x10 = gain * 10;

    for (size_t i = 0; i < frames; i++) {
        int v = (samples[i * 2] - dc[0] + samples[i * 2 + 1] - dc[1]) / 2 * gain;
        v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        samples[i * 2] = samples[i * 2 + 1] = v;
    }
    ESP_LOGI(TAG, "Micros : crête G %d D %d, continu %d/%d, niveau %d, gain x%.1f",
             peak[0], peak[1], dc[0], dc[1], (bin + 1) << 7, gain);
}

static bool run_mic_test(uint8_t *buf)
{
    s_state = AUDIO_RECORDING;
    if (esp_codec_dev_open(s_mic, (esp_codec_dev_sample_info_t *)&FMT) != ESP_CODEC_DEV_OK) return false;
    esp_codec_dev_set_in_gain(s_mic, s_volume * MIC_GAIN_MAX_DB / 100.0f);
    bool ok = true;
    for (size_t off = 0; off < TEST_BYTES && ok && !s_stop; off += CHUNK) {
        int n = TEST_BYTES - off < CHUNK ? TEST_BYTES - off : CHUNK;
        ok = esp_codec_dev_read(s_mic, buf + off, n) == ESP_CODEC_DEV_OK;
    }
    esp_codec_dev_close(s_mic);
    if (!ok || s_stop) return ok;

    const int16_t *samples = (const int16_t *)buf;
    int peak = 0;
    for (size_t i = 0; i < TEST_BYTES / sizeof(int16_t); i++) {
        int v = abs(samples[i]);
        if (v > peak) peak = v;
    }
    s_peak = peak * 100 / 32768;
    prepare_playback((int16_t *)buf, TEST_BYTES / (CHANNELS * sizeof(int16_t)));

    s_state = AUDIO_PLAYING;
    if (!speaker_start()) return false;
    ok = play(buf, TEST_BYTES);
    speaker_stop();
    return ok;
}

// Synthétise la mélodie bloc par bloc (aucun gros tampon).
static bool run_music(uint8_t *buf)
{
    s_state = AUDIO_MUSIC;
    if (!speaker_start()) return false;
    int16_t *out = (int16_t *)buf;
    const size_t frames = CHUNK / (CHANNELS * sizeof(int16_t));
    size_t fill = 0;
    bool ok = true;
    for (size_t k = 0; k < sizeof(MELODY) / sizeof(MELODY[0]) && ok && !s_stop; k++) {
        const int length = MELODY[k].beats * BEAT_SAMPLES;
        const float step = 2.0f * (float)M_PI * MELODY[k].hz / SAMPLE_RATE;
        float phase = 0, envelope = 1.0f;
        for (int i = 0; i < length && ok; i++) {
            float attack = i < 160 ? i / 160.0f : 1.0f;
            float release = length - i < 400 ? (length - i) / 400.0f : 1.0f;
            float v = (sinf(phase) + 0.3f * sinf(2 * phase)) * envelope * attack * release;
            phase += step;
            if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
            envelope *= 0.99988f;
            out[fill * 2] = out[fill * 2 + 1] = (int16_t)(v * 18000.0f);
            if (++fill == frames) {
                ok = play(buf, CHUNK);
                fill = 0;
            }
        }
    }
    speaker_stop();
    return ok;
}

static void audio_task(void *arg)
{
    bool music = arg != NULL;
    uint8_t *buf = heap_caps_malloc(music ? CHUNK : TEST_BYTES, MALLOC_CAP_SPIRAM);
    bool ok = buf && codecs_ready() && (music ? run_music(buf) : run_mic_test(buf));
    heap_caps_free(buf);
    if (!ok) ESP_LOGE(TAG, "Test audio en échec");
    s_state = ok ? AUDIO_IDLE : AUDIO_ERROR;
    vTaskDelete(NULL);
}

static bool busy(void)
{
    return s_state == AUDIO_RECORDING || s_state == AUDIO_PLAYING || s_state == AUDIO_MUSIC ||
           s_state == AUDIO_VOICE;
}

// Réserve les codecs pour un seul usage à la fois.
static bool claim(audio_state_t state)
{
    portENTER_CRITICAL(&s_claim_lock);
    bool free_ = !busy();
    if (free_) s_state = state;
    portEXIT_CRITICAL(&s_claim_lock);
    return free_;
}

static void start(bool music)
{
    if (!claim(music ? AUDIO_MUSIC : AUDIO_RECORDING)) return;
    s_stop = false;
    s_volume = settings_volume();
    if (xTaskCreate(audio_task, "audio_test", 4096, music ? (void *)1 : NULL, 5, NULL) != pdPASS) {
        s_state = AUDIO_ERROR;
    }
}

audio_state_t svc_audio_state(void)
{
    return s_state;
}

int svc_audio_last_peak(void)
{
    return s_peak;
}

int svc_audio_playback_gain_x10(void)
{
    return s_gain_x10;
}

void svc_audio_mic_test(void)
{
    start(false);
}

void svc_audio_music_toggle(void)
{
    if (s_state == AUDIO_MUSIC) {
        s_stop = true;
    } else {
        start(true);
    }
}

void svc_audio_set_volume(int percent)
{
    s_volume = percent;
}

void svc_audio_stop(void)
{
    if (busy()) s_stop = true;
}

// Laisse le temps à un test ou à une conversation précédente de finir.
static bool voice_claim(void)
{
    for (int i = 0; i < 100; i++) {
        if (claim(AUDIO_VOICE)) {
            if (codecs_ready()) return true;
            s_state = AUDIO_ERROR;
            return false;
        }
        s_stop = true;
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    return false;
}

// Valeur efficace d'un bloc stéréo, composante continue retirée.
static float chunk_rms(const int16_t *samples)
{
    float sum = 0, squares = 0;
    for (size_t i = 0; i < VOICE_FRAMES; i++) {
        float v = (samples[i * 2] + samples[i * 2 + 1]) * 0.5f;
        sum += v;
        squares += v * v;
    }
    float mean = sum / VOICE_FRAMES;
    float variance = squares / VOICE_FRAMES - mean * mean;
    return variance > 0 ? sqrtf(variance) : 0;
}

// Mélange les deux micros, retire leur composante continue (suivie bloc après
// bloc) et remonte le niveau. Le gain ne fait que baisser, dès qu'un bloc
// saturerait ; le relais ajuste ensuite le niveau sur la phrase entière.
static void condition(const int16_t *stereo, int16_t *mono, float *dc, float *gain, bool adapt)
{
    static int16_t mixed[VOICE_FRAMES];
    int32_t sum = 0;
    for (size_t i = 0; i < VOICE_FRAMES; i++) {
        mixed[i] = (stereo[i * 2] + stereo[i * 2 + 1]) / 2;
        sum += mixed[i];
    }
    float mean = (float)sum / VOICE_FRAMES;
    float start = isnan(*dc) ? mean : *dc;
    float end = isnan(*dc) ? mean : *dc + (mean - *dc) * 0.2f;
    float peak = 0;
    for (size_t i = 0; i < VOICE_FRAMES; i++) {
        float v = fabsf(mixed[i] - (start + (end - start) * i / VOICE_FRAMES));
        if (v > peak) peak = v;
    }
    if (adapt && peak * *gain > VOICE_PEAK) {
        *gain = VOICE_PEAK / peak < 1.0f ? 1.0f : VOICE_PEAK / peak;
    }
    for (size_t i = 0; i < VOICE_FRAMES; i++) {
        float v = (mixed[i] - (start + (end - start) * i / VOICE_FRAMES)) * *gain;
        mono[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
    }
    *dc = end;
}

int svc_audio_voice_listen(const voice_sink_t *sink, const volatile voice_ctl_t *ctl)
{
    static int16_t stereo[CHUNK / sizeof(int16_t)], mono[VOICE_FRAMES]; // réservés par voice_claim
    const int max_chunks = VOICE_MAX_SECONDS * SAMPLE_RATE / VOICE_FRAMES;
    if (!voice_claim()) return -1;
    if (esp_codec_dev_open(s_mic, (esp_codec_dev_sample_info_t *)&FMT) != ESP_CODEC_DEV_OK) {
        s_state = AUDIO_IDLE;
        return -1;
    }
    esp_codec_dev_set_in_gain(s_mic, VOICE_GAIN_DB);

    float floor_rms = VOICE_MAX_FLOOR, loudest = 0, dc = NAN, gain = VOICE_MAX_GAIN;
    int chunks = 0, voiced = 0, silent = 0, again = 0;
    bool speech = false, paused = false, ok = true;
    char hint = 0;
    while (chunks < max_chunks && *ctl == VOICE_GO) {
        if (esp_codec_dev_read(s_mic, stereo, CHUNK) != ESP_CODEC_DEV_OK) {
            ok = false;
            break;
        }
        bool click = ++chunks <= VOICE_SKIP_CHUNKS;
        condition(stereo, mono, &dc, &gain, !click);
        sink->block(sink->ctx, mono, VOICE_FRAMES);
        if (click) continue;
        float rms = chunk_rms(stereo);
        s_level = rms >= 3000 ? 100 : (int)(rms / 30);
        if (rms > loudest) loudest = rms;
        // Le bruit de fond suit vite les creux et remonte lentement.
        if (rms < floor_rms) floor_rms = rms;
        else floor_rms += (rms - floor_rms) * 0.005f;
        float threshold = floor_rms * 3 > VOICE_MIN_RMS ? floor_rms * 3 : VOICE_MIN_RMS;
        if (rms > threshold) {
            silent = 0;
            if (++voiced >= VOICE_START_CHUNKS) speech = true;
            if (paused && ++again >= VOICE_RESUME_CHUNKS) {
                paused = false;
                sink->pause(sink->ctx, false);
            }
        } else {
            silent++;
            again = 0;
            if (!speech) voiced = 0;
        }
        if (speech && !paused && silent == VOICE_PAUSE_CHUNKS) {
            paused = true;
            sink->pause(sink->ctx, true);
        }
        hint = sink->hint(sink->ctx);
        if (speech && paused && silent >= VOICE_PAUSE_CHUNKS && hint == 'G') break;
        if (speech && silent >= (paused && hint == 'W' ? VOICE_OPEN_CHUNKS : VOICE_SILENCE_CHUNKS)) break;
        if (!speech && chunks >= VOICE_WAIT_CHUNKS) break;
    }
    esp_codec_dev_close(s_mic);
    s_level = 0;
    s_state = AUDIO_IDLE;
    ESP_LOGI(TAG, "Voix : %d blocs, parole %d, bruit %d, max %d, gain x%.1f, conseil %c", chunks,
             speech, (int)floor_rms, (int)loudest, gain, hint ? hint : '-');
    if (!ok) return -1;
    return *ctl != VOICE_ABORT && chunks > VOICE_SKIP_CHUNKS && (speech || *ctl == VOICE_FINISH);
}

bool svc_audio_voice_stream(voice_source_t source, void *ctx, const volatile voice_ctl_t *ctl)
{
    static int16_t block[CHUNK / sizeof(int16_t)], mono[VOICE_FRAMES]; // réservés par voice_claim
    if (!voice_claim()) return false;
    s_volume = settings_volume();
    bool ok = speaker_start();
    while (ok && *ctl == VOICE_GO) {
        int n = source(ctx, mono, VOICE_FRAMES);
        if (n < 0) break;
        int peak = 0;
        for (int i = 0; i < (int)VOICE_FRAMES; i++) {
            int16_t v = i < n ? mono[i] : 0;
            block[i * 2] = block[i * 2 + 1] = v;
            if (abs(v) > peak) peak = abs(v);
        }
        s_level = peak >= 16384 ? 100 : peak * 100 / 16384;
        ok = esp_codec_dev_write(s_speaker, block, CHUNK) == ESP_CODEC_DEV_OK;
    }
    s_level = 0;
    if (ok) speaker_stop();
    s_state = AUDIO_IDLE;
    return ok;
}

int svc_audio_level(void)
{
    return s_level;
}
