#include "app_settings.h"
#include "app_shell.h"
#include "app_settings_pages.h"
#include "ui_theme.h"

void app_settings_open(void)
{
    static const shell_tile_t tiles[] = {
        { LV_SYMBOL_WIFI, NULL, "WI-FI", settings_wifi_open },
        { LV_SYMBOL_VOLUME_MAX, NULL, "AUDIO", settings_audio_open },
        { LV_SYMBOL_EYE_OPEN, NULL, "AFFICHAGE", settings_display_open },
        { LV_SYMBOL_BATTERY_FULL, NULL, "ALIMENTATION", settings_power_open },
        { LV_SYMBOL_LIST, NULL, "A PROPOS", settings_about_open },
        { LV_SYMBOL_POWER, NULL, "VEILLE", settings_sleep_open },
    };
    lv_obj_t *page = shell_open("Reglages");
    if (page) shell_tiles(page, tiles, sizeof(tiles) / sizeof(tiles[0]));
}
