#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "bsp/esp-bsp.h"
#include "bsp/display.h"
#include "app_clock.h"
#include "app_coach.h"
#include "app_image.h"
#include "app_info.h"
#include "app_settings.h"
#include "app_settings_pages.h"
#include "app_shell.h"
#include "app_weather.h"
#include "mc_client.h"
#include "mc_ota.h"
#include "mc_ui.h"
#include "mc_wg.h"
#include "svc_i2c.h"
#include "svc_imu.h"
#include "svc_power.h"
#include "svc_rtc.h"
#include "svc_settings.h"
#include "svc_sleep.h"
#include "svc_wifi.h"
#include "ui_assets.h"
#include "ui_theme.h"
#include "sdkconfig.h"

static const char *TAG = "mc_kiosk";

static TaskHandle_t s_poll_task;
static lv_obj_t *s_mc_page;

// Demandes envoyées à la tâche de polling.
#define NOTIFY_RESCAN (1u << 0)
#define NOTIFY_WEATHER (1u << 1)
#define WEATHER_PERIOD_US (10 * 60 * 1000000LL)

// Appelé depuis la tâche LVGL : réveille seulement la tâche de polling.
static void request_rescan(void)
{
    if (s_poll_task) xTaskNotify(s_poll_task, NOTIFY_RESCAN, eSetBits);
}

static void request_weather(void)
{
    if (s_poll_task) xTaskNotify(s_poll_task, NOTIFY_WEATHER, eSetBits);
}

static void open_weather(void)
{
    shell_go_home();
    app_weather_open();
    request_weather();
}

// Depuis la page Mission Control : le retour doit y revenir.
static void open_weather_from_page(void)
{
    app_weather_open();
    request_weather();
}

static void header_weather(lv_event_t *e)
{
    open_weather();
}

static void header_settings(lv_event_t *e)
{
    shell_go_home();
    app_settings_open();
}

static void header_network(lv_event_t *e)
{
    shell_go_home();
    settings_wifi_open(e);
}

static void header_clock(lv_event_t *e)
{
    shell_go_home();
    app_clock_open();
}

static void show_error(const char *message)
{
    bsp_display_lock(0);
    mc_ui_show_error(message);
    bsp_display_unlock();
}

static void poll_task(void *arg)
{
    bool tunnel_ready = false;
    bool logged_in = false;
    static mc_summary_t summary; // trop gros pour la pile de la tâche
    uint32_t requests = 0;
    static mc_weather_t weather;
    int64_t weather_at = 0; // 0 : jamais reçue

    while (1) {
        if (!svc_wifi_wait_connected(CONFIG_MC_POLL_INTERVAL_SECONDS * 1000)) {
            logged_in = false;
            show_error("Wi-Fi non connecte - voir Reglages > Wi-Fi.");
            continue;
        }
        if (!tunnel_ready) {
            esp_err_t wg = mc_wg_connect();
            // Heure pas encore synchronisée : on réessaiera au prochain tour.
            tunnel_ready = (wg != ESP_ERR_NOT_FINISHED);
            if (wg != ESP_OK) {
                show_error("Tunnel WireGuard KO - verifier cles et endpoint.");
                ESP_LOGW(TAG, "WireGuard KO, tentative de polling direct malgré tout");
            }
        }

        esp_err_t err = ESP_OK;
        if (!logged_in) {
            err = mc_login();
            logged_in = (err == ESP_OK);
        }
        if (logged_in && (requests & NOTIFY_RESCAN)) {
            bsp_display_lock(0);
            mc_ui_show_notice("rescan...");
            bsp_display_unlock();
            if (mc_rescan() != ESP_OK) ESP_LOGW(TAG, "Rescan KO ou trop long");
        }
        if (logged_in) {
            err = mc_fetch_summary(&summary);
            if (err != ESP_OK) {
                logged_in = false; // mc_fetch_summary a déjà retenté un login une fois
            }
        }

        if (err == ESP_OK && logged_in) {
            bsp_display_lock(0);
            mc_ui_update(&summary);
            bsp_display_unlock();
            mc_ota_mark_valid();
            if (!weather_at || (requests & NOTIFY_WEATHER) ||
                esp_timer_get_time() - weather_at >= WEATHER_PERIOD_US) {
                if (mc_fetch_weather(&weather) == ESP_OK) {
                    weather_at = esp_timer_get_time();
                    bsp_display_lock(0);
                    app_weather_update(&weather);
                    bsp_display_unlock();
                }
            }
            mc_ota_check();
        } else {
            show_error("Mission Control inaccessible - verifier Wi-Fi, hote, mot de passe.");
        }

        // Dort jusqu'au prochain poll, ou moins si un rescan est demandé.
        requests = 0;
        xTaskNotifyWait(0, UINT32_MAX, &requests, pdMS_TO_TICKS(CONFIG_MC_POLL_INTERVAL_SECONDS * 1000));
    }
}

static void open_mission_control(lv_event_t *e)
{
    shell_show(s_mc_page, "Mission Control");
}

static void open_english_coach(lv_event_t *e)
{
    app_coach_open();
}

static void open_image_generator(lv_event_t *e)
{
    app_image_open();
}

static void open_news(lv_event_t *e)
{
    app_news_open();
}

static void open_llmfit(lv_event_t *e)
{
    app_llmfit_open();
}

static void open_aisystem(lv_event_t *e)
{
    app_aisystem_open();
}

static void build_ui(void)
{
    static const shell_tile_t apps[] = {
        { NULL, &img_logo, "MISSION CONTROL", open_mission_control },
        { NULL, &img_robot, "ENGLISH COACH", open_english_coach },
        { LV_SYMBOL_IMAGE, NULL, "IMAGE GENERATOR", open_image_generator },
        { LV_SYMBOL_GPS, NULL, "WORLDWIDE NEWS", open_news },
        { LV_SYMBOL_SETTINGS, NULL, "LLMFIT", open_llmfit },
        { LV_SYMBOL_CHARGE, NULL, "AI SYSTEM", open_aisystem },
    };

    lv_display_t *display = lv_display_get_default();
    lv_display_set_theme(display, lv_theme_default_init(display, COLOR_CYAN, COLOR_DORMANT,
                                                        true, &lv_font_montserrat_14));
    shell_init();
    shell_set_header_actions(header_weather, header_settings, header_network, header_clock);
    lv_obj_t *home = shell_open("Accueil");
    shell_tiles(home, apps, sizeof(apps) / sizeof(apps[0]));

    // La page Mission Control reste en mémoire : le polling la met à jour
    // même quand elle n'est pas affichée.
    s_mc_page = lv_obj_create(shell_content());
    lv_obj_remove_style_all(s_mc_page);
    lv_obj_set_size(s_mc_page, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_mc_page, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(s_mc_page, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_mc_page, LV_OBJ_FLAG_HIDDEN);
    mc_ui_build(s_mc_page, request_rescan, open_weather_from_page);
}

void app_main(void)
{
    svc_sleep_release(); // après une veille profonde, le rétroéclairage est encore figé
    ESP_ERROR_CHECK(settings_init());
    bsp_display_start();

    // Les périphériques annexes ne doivent pas empêcher le démarrage.
    svc_i2c_probe_board();
    ESP_ERROR_CHECK_WITHOUT_ABORT(svc_power_init());
    ESP_ERROR_CHECK_WITHOUT_ABORT(svc_rtc_init());

    ESP_ERROR_CHECK_WITHOUT_ABORT(svc_wifi_start());

    bsp_display_lock(0);
    build_ui();
    svc_sleep_auto_start();
    bsp_display_unlock();
    ESP_ERROR_CHECK_WITHOUT_ABORT(bsp_display_brightness_set(settings_brightness()));

    ESP_ERROR_CHECK_WITHOUT_ABORT(svc_imu_start());

    xTaskCreate(poll_task, "mc_poll", 8192, NULL, 5, &s_poll_task);
}
