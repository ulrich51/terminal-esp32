idf_component_register(
    SRCS "main.c" "mc_client.c" "mc_ui.c" "mc_wg.c" "mc_ota.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_client json lwip esp_wireguard app_update esp_app_format esp_timer
)
