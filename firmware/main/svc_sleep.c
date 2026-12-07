#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_wifi.h"
#include "lvgl.h"
#include "svc_power.h"
#include "svc_sleep.h"

static const char *TAG = "svc_sleep";

#define WAKE_BUTTON GPIO_NUM_0 // BOOT

void svc_sleep_release(void)
{
    gpio_deep_sleep_hold_dis();
    gpio_hold_dis(BSP_LCD_BACKLIGHT);
}

void svc_sleep_now(void)
{
    ESP_LOGI(TAG, "veille profonde");
    esp_wifi_stop();
    // Rétroéclairage : niveau haut = éteint (logique inversée du BSP), figé pendant la veille.
    bsp_display_brightness_set(0);
    ledc_stop(LEDC_LOW_SPEED_MODE, CONFIG_BSP_DISPLAY_BRIGHTNESS_LEDC_CH, 1);
    gpio_hold_en(BSP_LCD_BACKLIGHT);
    gpio_deep_sleep_hold_en();

    rtc_gpio_pullup_en(WAKE_BUTTON);
    rtc_gpio_pulldown_dis(WAKE_BUTTON);
    esp_sleep_enable_ext0_wakeup(WAKE_BUTTON, 0);
    esp_deep_sleep_start();
}

static void idle_tick(lv_timer_t *timer)
{
    if (lv_display_get_inactive_time(NULL) < SLEEP_IDLE_MS) return;
    // Branché en USB : le terminal reste allumé (veille automatique sur batterie seulement).
    power_status_t power;
    svc_power_read(&power);
    if (!power.usb_present) svc_sleep_now();
}

void svc_sleep_auto_start(void)
{
    lv_timer_create(idle_tick, 10000, NULL);
}
