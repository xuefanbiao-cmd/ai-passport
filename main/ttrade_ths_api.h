#pragma once

#include "esp_err.h"
#include "ttrade_core.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TTR_THS_API_KEY_MAX_LEN 256
#define TTR_THS_MAX_DAILY_BARS 60
#define TTR_THS_MAX_TRADING_DAYS 300

typedef struct {
    char code[TTR_CODE_LEN];
    int64_t last_price_fen;
    int64_t previous_close_fen;
    int64_t turnover_fen;
    int64_t volume_shares;
} ttr_ths_quote_t;

typedef struct {
    int64_t date_ms;
    int64_t close_price_fen;
} ttr_ths_daily_bar_t;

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
 * The API data.timestamp is the upstream data-ready time and may be null when
 * no valid upstream data exists; the output timestamp is 0 in that case.
 * Simulated trades require a non-null, fresh source timestamp plus the official
 * trading calendar and current continuous-session check.
 */
esp_err_t ttr_ths_fetch_snapshots(const char *const *codes, size_t code_count,
                                  ttr_ths_quote_t *quotes, size_t quote_capacity,
                                  size_t *quote_count, int64_t *data_timestamp_ms);

/* Fetch one symbol's daily forward-adjusted history; keep at most 60 latest bars. */
esp_err_t ttr_ths_fetch_daily_bars(const char *code, int64_t start_ms, int64_t end_ms,
                                   ttr_ths_daily_bar_t *bars, size_t bar_capacity,
                                   size_t *bar_count, int64_t *data_timestamp_ms);

/* Fetch the official rolling one-year A-share trading calendar (YYYYMMDD values). */
esp_err_t ttr_ths_fetch_trading_days(uint32_t *days, size_t day_capacity,
                                     size_t *day_count, int64_t *data_timestamp_ms);

#ifdef __cplusplus
}
#endif
