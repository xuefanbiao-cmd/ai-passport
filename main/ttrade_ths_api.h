#pragma once

#include "esp_err.h"
#include "ttrade_core.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TTR_THS_API_KEY_MAX_LEN 256
#define TTR_THS_MAX_RESPONSE_BYTES 8192

typedef struct {
    char code[TTR_CODE_LEN];
    int64_t last_price_fen;
    int64_t previous_close_fen;
    int64_t turnover_fen;
    int64_t volume_shares;
} ttr_ths_quote_t;

/*
 * Set a runtime-only API key. The key is deliberately not written to NVS or
 * logs because the baseline partition does not enable NVS/flash encryption.
 * The caller owns the input string; this module copies it into private RAM.
 */
esp_err_t ttr_ths_api_set_key(const char *api_key);
void ttr_ths_api_clear_key(void);
bool ttr_ths_api_has_key(void);

/*
 * Fetch one snapshot batch (1..10 A-share codes, six digits without suffix).
 * This function performs blocking HTTPS I/O and MUST run in a worker task,
 * never from an LVGL callback or the button event callback.
 *
 * Returns ESP_OK only for HTTP 200 and API envelope code == 0. A successful
 * response may contain fewer records than requested; caller must match by code.
 */
esp_err_t ttr_ths_fetch_snapshots(const char *const *codes, size_t code_count,
                                  ttr_ths_quote_t *quotes, size_t quote_capacity,
                                  size_t *quote_count, int64_t *data_timestamp_ms);

#ifdef __cplusplus
}
#endif
