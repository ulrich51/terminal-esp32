idf_component_register(
    SRCS "main.c" "mc_client.c" "mc_ui.c" "mc_wg.c" "mc_ota.c"
         "ui_theme.c" "app_shell.c" "app_clock.c" "app_time.c" "app_weather.c" "ui_assets.c"
         "app_settings.c" "app_settings_wifi.c" "app_settings_device.c"
         "svc_settings.c" "svc_i2c.c" "svc_power.c" "svc_rtc.c"
         "svc_wifi.c" "svc_prov.c" "svc_audio.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_client esp_http_server json lwip esp_wireguard app_update esp_app_format esp_timer esp_driver_i2c esp_driver_tsens esp_hw_support spi_flash esp_psram
)
