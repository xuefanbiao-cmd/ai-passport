#include "ttrade_time.h"

#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include <time.h>

#define TTR_TIME_VALID_EPOCH 1700000000LL

static bool s_sntp_initialized;

bool ttr_time_is_valid(void)
{
    time_t now = time(NULL);
    return (int64_t)now >= TTR_TIME_VALID_EPOCH;
}

esp_err_t ttr_time_ensure_synced(uint32_t timeout_ms)
{
    if (ttr_time_is_valid()) return ESP_OK;

    if (!s_sntp_initialized) {
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
        config.smooth_sync = false;
        config.wait_for_sync = true;
        config.start = true;
        esp_err_t err = esp_netif_sntp_init(&config);
        if (err != ESP_OK) return err;
        s_sntp_initialized = true;
    }

    esp_err_t err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(timeout_ms));
    if (err != ESP_OK) return err;
    return ttr_time_is_valid() ? ESP_OK : ESP_ERR_INVALID_STATE;
}
