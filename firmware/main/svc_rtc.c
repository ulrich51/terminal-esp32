#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "esp_sntp.h"
#include "svc_i2c.h"
#include "svc_rtc.h"

#define RTC_ADDR 0x51
#define RTC_REG_SECONDS 0x04 // 7 registres BCD : s, min, h, jour, jsem, mois, an
#define RTC_OSC_STOPPED 0x80 // bit 7 des secondes : contenu non garanti
#define TZ_PARIS "CET-1CEST,M3.5.0,M10.5.0/3"

static const char *TAG = "rtc";
static i2c_master_dev_handle_t s_rtc;
static bool s_valid;
static time_t s_last_sync;

static int from_bcd(uint8_t v)
{
    return (v >> 4) * 10 + (v & 0x0F);
}

static uint8_t to_bcd(int v)
{
    return ((v / 10) << 4) | (v % 10);
}

// Jours depuis le 1970-01-01 (calendrier grégorien), pour convertir une
// date UTC sans dépendre du fuseau (timegm n'existe pas dans newlib).
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    int era = y / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (int64_t)era * 146097 + doe - 719468;
}

esp_err_t svc_rtc_init(void)
{
    setenv("TZ", TZ_PARIS, 1);
    tzset();

    esp_err_t err = svc_i2c_dev_add(RTC_ADDR, &s_rtc);
    if (err != ESP_OK) return err;
    uint8_t r[7];
    err = svc_i2c_dev_read(s_rtc, RTC_REG_SECONDS, r, sizeof(r));
    if (err != ESP_OK) return err;

    int sec = from_bcd(r[0] & 0x7F), min = from_bcd(r[1] & 0x7F), hour = from_bcd(r[2] & 0x3F);
    int day = from_bcd(r[3] & 0x3F), month = from_bcd(r[5] & 0x1F), year = 2000 + from_bcd(r[6]);
    if ((r[0] & RTC_OSC_STOPPED) || year < 2025 || month < 1 || month > 12 || day < 1 || day > 31) {
        ESP_LOGW(TAG, "RTC non réglée, attente de la synchro réseau");
        return ESP_OK;
    }
    const struct timeval tv = {
        .tv_sec = days_from_civil(year, month, day) * 86400 + hour * 3600 + min * 60 + sec,
    };
    settimeofday(&tv, NULL);
    s_valid = true;
    ESP_LOGI(TAG, "Heure reprise de la RTC : %04d-%02d-%02d %02d:%02d UTC", year, month, day, hour, min);
    return ESP_OK;
}

esp_err_t svc_rtc_save_system_time(void)
{
    s_valid = true;
    if (!s_rtc) return ESP_ERR_INVALID_STATE;
    time_t now = time(NULL);
    struct tm t;
    gmtime_r(&now, &t);
    const uint8_t cmd[8] = {
        RTC_REG_SECONDS,
        to_bcd(t.tm_sec), to_bcd(t.tm_min), to_bcd(t.tm_hour),
        to_bcd(t.tm_mday), t.tm_wday, to_bcd(t.tm_mon + 1), to_bcd(t.tm_year % 100),
    };
    esp_err_t err = i2c_master_transmit(s_rtc, cmd, sizeof(cmd), 100);
    if (err == ESP_OK) ESP_LOGI(TAG, "RTC mise à l'heure");
    return err;
}

bool svc_rtc_time_valid(void)
{
    return s_valid;
}

static void synced(struct timeval *tv)
{
    s_last_sync = tv->tv_sec;
    ESP_LOGI(TAG, "Heure synchronisée par NTP");
    svc_rtc_save_system_time();
}

esp_err_t svc_rtc_sntp_start(void)
{
    static bool initialized;
    if (initialized) {
        if (!esp_sntp_enabled()) return esp_netif_sntp_start();
        return ESP_OK;
    }
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(3,
        ESP_SNTP_SERVER_LIST("fr.pool.ntp.org", "time.cloudflare.com", "pool.ntp.org"));
    config.sync_cb = synced;
    esp_err_t err = esp_netif_sntp_init(&config);
    initialized = err == ESP_OK;
    return err;
}

void svc_rtc_sntp_stop(void)
{
    if (esp_sntp_enabled()) esp_sntp_stop();
}

time_t svc_rtc_last_sync(void)
{
    return s_last_sync;
}

esp_err_t svc_rtc_set_local(struct tm *local)
{
    local->tm_isdst = -1; // la règle Europe/Paris décide
    const struct timeval tv = { .tv_sec = mktime(local) };
    if (tv.tv_sec < 0) return ESP_ERR_INVALID_ARG;
    settimeofday(&tv, NULL);
    return svc_rtc_save_system_time();
}
