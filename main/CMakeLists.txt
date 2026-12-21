idf_component_register(
    SRCS "main.c"
         "ttrade_core.c"
         "ttrade_storage.c"
         "ttrade_ths_api.c"
         "ttrade_wifi.c"
         "ttrade_wifi_security.c"
         "ttrade_market.c"
         "ttrade_key_input.c"
         "ttrade_watchlist_storage.c"
         "ttrade_app.c"
         "ttrade_time.c"
         "demo_radio.c"
    INCLUDE_DIRS "."
    REQUIRES bsp bt esp_event esp_hw_support esp_http_client esp_netif esp_timer esp_wifi json mbedtls nvs_flash
)
