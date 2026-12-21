#include "ttrade_app.h"
#include "esp_log.h"

void app_main(void)
{
    esp_err_t err = ttrade_app_start();
    if (err != ESP_OK) {
        ESP_LOGE("ttrade_app", "Application startup failed: %s", esp_err_to_name(err));
    }
}
