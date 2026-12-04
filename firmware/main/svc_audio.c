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

static const char *TAG = "audio";
static esp_codec_dev_handle_t s_speaker;
static esp_codec_dev_handle_t s_mic;
static volatile audio_state_t s_state;
static int s_peak;
static int s_gain_x10 = 10;
static volatile int s_volume; // volume demandé, appliqué par la tâche audio
static volatile bool s_stop;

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
    return s_state == AUDIO_RECORDING || s_state == AUDIO_PLAYING || s_state == AUDIO_MUSIC;
}

static void start(bool music)
{
    if (busy()) return;
    s_stop = false;
    s_volume = settings_volume();
    s_state = music ? AUDIO_MUSIC : AUDIO_RECORDING;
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
