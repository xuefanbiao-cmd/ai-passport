#pragma once

#include "esp_err.h"
#include "ttrade_ths_api.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TTR_MARKET_STALE_AFTER_MS 90000

typedef enum {
    TTR_MARKET_STOPPED = 0,
    TTR_MARKET_WAIT_WIFI,
    TTR_MARKET_WAIT_KEY,
    TTR_MARKET_SYNC_TIME,
    TTR_MARKET_WAIT_WATCHLIST,
    TTR_MARKET_FETCHING,
    TTR_MARKET_READY,
    TTR_MARKET_ERROR,
} ttr_market_state_t;

typedef struct {
    ttr_ths_quote_t quote;
    int64_t source_timestamp_ms;
    int64_t received_at_us;
} ttr_market_quote_t;

typedef struct {
    bool rsi_valid;
    bool macd_valid;
    double rsi14;
    double macd;
    double signal;
    double histogram;
    int64_t source_timestamp_ms;
    size_t sample_count;
} ttr_market_indicators_t;

typedef struct {
    ttr_market_state_t state;
    esp_err_t last_error;
    size_t watchlist_count;
    size_t quote_count;
    uint32_t quote_age_ms;
    bool quote_stale;
    bool calendar_ready;
} ttr_market_status_t;

/* Start/stop the background poller. All HTTP work stays outside UI callbacks. */
esp_err_t ttr_market_start(void);
void ttr_market_stop(void);

/* Replace the watchlist atomically. Codes are six-digit A-share codes. */
esp_err_t ttr_market_set_watchlist(const char *const *codes, size_t count);
esp_err_t ttr_market_get_quote(const char *code, ttr_market_quote_t *out);
esp_err_t ttr_market_get_indicators(const char *code, ttr_market_indicators_t *out);
esp_err_t ttr_market_get_watchlist(char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN], size_t *count);
void ttr_market_get_status(ttr_market_status_t *out);
/* Returns true only inside a calendar-confirmed A-share continuous session. */
bool ttr_market_get_trade_clock(int64_t source_timestamp_ms, uint32_t *trade_day, uint32_t *timestamp);
