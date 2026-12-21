#pragma once

#include "esp_err.h"
#include <stdbool.h>

typedef enum {
    TTR_WIFI_OFF = 0,
    TTR_WIFI_STARTING,
    TTR_WIFI_ADVERTISING,
    TTR_WIFI_BLE_CONNECTED,
    TTR_WIFI_CONNECTING,
    TTR_WIFI_CONNECTED,
    TTR_WIFI_FAILED,
} ttr_wifi_state_t;

/* Start NimBLE BLUFI and Wi-Fi STA. Credentials remain in RAM only. */
esp_err_t ttrade_wifi_start(void);
esp_err_t ttrade_wifi_stop(void);
ttr_wifi_state_t ttrade_wifi_get_state(void);
bool ttrade_wifi_is_connected(void);
const char *ttrade_wifi_get_ip(void);
const char *ttrade_wifi_get_ssid(void);
