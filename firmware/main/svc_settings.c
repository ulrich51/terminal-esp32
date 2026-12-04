#include <string.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "svc_settings.h"

#define NS "settings"

static int s_volume = 60;
static int s_brightness = 80;
static bool s_time_auto = true;

static int clamp(int v, int min, int max)
{
    return v < min ? min : v > max ? max : v;
}

static void save_u8(const char *key, uint8_t value)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) return;
    if (nvs_set_u8(h, key, value) == ESP_OK) nvs_commit(h);
    nvs_close(h);
}

esp_err_t settings_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) return err;

    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t v;
        if (nvs_get_u8(h, "volume", &v) == ESP_OK) s_volume = clamp(v, 0, 100);
        if (nvs_get_u8(h, "bright", &v) == ESP_OK) s_brightness = clamp(v, 10, 100);
        if (nvs_get_u8(h, "ntp", &v) == ESP_OK) s_time_auto = v != 0;
        nvs_close(h);
    }
    return ESP_OK;
}

int settings_volume(void)
{
    return s_volume;
}

int settings_brightness(void)
{
    return s_brightness;
}

void settings_set_volume(int percent)
{
    int v = clamp((percent + 2) / 5 * 5, 0, 100);
    if (v == s_volume) return;
    s_volume = v;
    save_u8("volume", v);
}

void settings_set_brightness(int percent)
{
    int v = clamp(percent, 10, 100);
    if (v == s_brightness) return;
    s_brightness = v;
    save_u8("bright", v);
}

bool settings_time_auto(void)
{
    return s_time_auto;
}

void settings_set_time_auto(bool enabled)
{
    if (enabled == s_time_auto) return;
    s_time_auto = enabled;
    save_u8("ntp", enabled);
}

bool settings_wifi_get(char *ssid, size_t ssid_size, char *pass, size_t pass_size)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t sn = ssid_size, pn = pass_size;
        bool ok = nvs_get_str(h, "ssid", ssid, &sn) == ESP_OK &&
                  nvs_get_str(h, "pass", pass, &pn) == ESP_OK;
        nvs_close(h);
        if (ok && ssid[0]) return true;
    }
    strlcpy(ssid, CONFIG_MC_WIFI_SSID, ssid_size);
    strlcpy(pass, CONFIG_MC_WIFI_PASSWORD, pass_size);
    return ssid[0] != '\0';
}

esp_err_t settings_wifi_set(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_str(h, "ssid", ssid);
    if (err == ESP_OK) err = nvs_set_str(h, "pass", pass);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
