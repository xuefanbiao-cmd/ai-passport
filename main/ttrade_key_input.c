#include "ttrade_key_input.h"

#include "ttrade_ths_api.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>

#define KEY_INPUT_STACK 3072
#define KEY_INPUT_MAX (TTR_THS_API_KEY_MAX_LEN - 1)

static const char *TAG = "ttrade_key_input";
static TaskHandle_t s_task;

static void wipe(char *buffer, size_t length)
{
    volatile char *p = buffer;
    for (size_t i = 0; i < length; ++i) p[i] = 0;
}

static void key_input_task(void *arg)
{
    (void)arg;
    char key[TTR_THS_API_KEY_MAX_LEN] = { 0 };

    for (;;) {
        printf("\r\n[THS] Enter Financial API key (input is not echoed):\r\n> ");
        fflush(stdout);
        size_t used = 0;
        bool overflow = false;
        for (;;) {
            int ch = fgetc(stdin);
            if (ch == EOF) {
                vTaskDelay(pdMS_TO_TICKS(100));
                continue;
            }
            if (ch == '\\r') continue;
            if (ch == '\\n') break;
            if (ch == 0x08 || ch == 0x7f) {
                if (used > 0) key[--used] = 0;
                continue;
            }
            if (ch < 0x21 || ch > 0x7e) continue;
            if (used >= KEY_INPUT_MAX) {
                overflow = true;
                continue;
            }
            key[used++] = (char)ch;
        }

        if (overflow || used == 0) {
            wipe(key, sizeof(key));
            printf("[THS] Invalid key length/characters. Try again.\r\n");
            continue;
        }

        key[used] = 0;
        esp_err_t err = ttr_ths_api_set_key(key);
        wipe(key, sizeof(key));
        if (err == ESP_OK) {
            printf("[THS] API key accepted (value hidden in firmware logs).\r\n");
            ESP_LOGI(TAG, "Financial API key configured in RAM");
            break;
        }
        printf("[THS] Key rejected. Try again.\r\n");
    }

    s_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t ttrade_key_input_start(void)
{
    if (s_task) return ESP_ERR_INVALID_STATE;
    if (xTaskCreate(key_input_task, "ths_key_input", KEY_INPUT_STACK, NULL,
                    3, &s_task) != pdPASS) {
        s_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
