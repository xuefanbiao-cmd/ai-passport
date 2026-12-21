#include "ttrade_market.h"

#include "ttrade_wifi.h"
#include "ttrade_time.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <string.h>
#include <time.h>

#define MARKET_TASK_STACK 6144
#define MARKET_TASK_PRIORITY 4
#define MARKET_REFRESH_SECONDS 60
#define MARKET_MAX_BACKOFF_SECONDS 300

static const char *TAG = "ttrade_market";
static char s_watchlist[TTR_MAX_SYMBOLS][TTR_CODE_LEN];
static size_t s_watchlist_count;
static ttr_market_quote_t s_quotes[TTR_MAX_SYMBOLS];
static size_t s_quote_count;
static ttr_market_indicators_t s_indicators[TTR_MAX_SYMBOLS];
static uint32_t s_history_loaded_day[TTR_MAX_SYMBOLS];
static uint32_t s_history_attempt_day[TTR_MAX_SYMBOLS];
static int64_t s_history_attempt_us[TTR_MAX_SYMBOLS];
static size_t s_history_cursor;
static uint32_t s_trading_days[TTR_THS_MAX_TRADING_DAYS];
static size_t s_trading_day_count;
static uint32_t s_calendar_loaded_day;
static uint32_t s_calendar_attempt_day;
static int64_t s_calendar_attempt_us;
static ttr_market_state_t s_state = TTR_MARKET_STOPPED;
static esp_err_t s_last_error = ESP_OK;
static TaskHandle_t s_task;
static SemaphoreHandle_t s_lock;
static volatile bool s_running;

static bool valid_code(const char *code)
{
    if (!code || strnlen(code, TTR_CODE_LEN) != 6) return false;
    for (size_t i = 0; i < 6; ++i) {
        if (code[i] < '0' || code[i] > '9') return false;
    }
    return code[0] == '6' || code[0] == '0' || code[0] == '2' ||
           code[0] == '3' || code[0] == '4' || code[0] == '8';
}

static void set_state(ttr_market_state_t state, esp_err_t error)
{
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_state = state;
        s_last_error = error;
        xSemaphoreGive(s_lock);
    }
}

esp_err_t ttr_market_set_watchlist(const char *const *codes, size_t count)
{
    if ((!codes && count != 0) || count > TTR_MAX_SYMBOLS) return ESP_ERR_INVALID_ARG;
    char next[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
    for (size_t i = 0; i < count; ++i) {
        if (!valid_code(codes[i])) return ESP_ERR_INVALID_ARG;
        for (size_t j = 0; j < i; ++j) {
            if (strcmp(codes[i], codes[j]) == 0) return ESP_ERR_INVALID_ARG;
        }
        memcpy(next[i], codes[i], 6);
    }
    if (!s_lock || xSemaphoreTake(s_lock, pdMS_TO_TICKS(250)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    memcpy(s_watchlist, next, sizeof(s_watchlist));
    s_watchlist_count = count;
    s_quote_count = 0;
    memset(s_quotes, 0, sizeof(s_quotes));
    memset(s_indicators, 0, sizeof(s_indicators));
    memset(s_history_loaded_day, 0, sizeof(s_history_loaded_day));
    memset(s_history_attempt_day, 0, sizeof(s_history_attempt_day));
    memset(s_history_attempt_us, 0, sizeof(s_history_attempt_us));
    s_history_cursor = 0;
    s_state = count == 0 ? TTR_MARKET_WAIT_WATCHLIST : TTR_MARKET_WAIT_WIFI;
    s_last_error = ESP_OK;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t ttr_market_get_watchlist(char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN], size_t *count)
{
    if (!codes || !count || !s_lock) return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    memcpy(codes, s_watchlist, sizeof(s_watchlist));
    *count = s_watchlist_count;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t ttr_market_get_quote(const char *code, ttr_market_quote_t *out)
{
    if (!valid_code(code) || !out || !s_lock) return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t result = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < s_quote_count; ++i) {
        if (strcmp(s_quotes[i].quote.code, code) == 0) {
            *out = s_quotes[i];
            result = ESP_OK;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    return result;
}

esp_err_t ttr_market_get_indicators(const char *code, ttr_market_indicators_t *out)
{
    if (!valid_code(code) || !out || !s_lock) return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t result = ESP_ERR_NOT_FOUND;
    for (size_t i = 0; i < s_watchlist_count; ++i) {
        if (strcmp(s_watchlist[i], code) == 0) {
            *out = s_indicators[i];
            if (out->rsi_valid || out->macd_valid) result = ESP_OK;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    return result;
}

static uint32_t trade_day_from_ms(int64_t timestamp_ms)
{
    if (timestamp_ms <= 0) return 0;
    time_t seconds = (time_t)(timestamp_ms / 1000);
    struct tm local;
    if (!localtime_r(&seconds, &local)) return 0;
    return (uint32_t)(local.tm_year + 1900) * 10000u +
           (uint32_t)(local.tm_mon + 1) * 100u + (uint32_t)local.tm_mday;
}

static bool calendar_contains_day_locked(uint32_t day)
{
    size_t low = 0, high = s_trading_day_count;
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        if (s_trading_days[mid] < day) low = mid + 1;
        else high = mid;
    }
    return low < s_trading_day_count && s_trading_days[low] == day;
}

static esp_err_t refresh_calendar_if_needed(void)
{
    if (!ttr_time_is_valid() || !s_lock) return ESP_ERR_INVALID_STATE;
    uint32_t today = trade_day_from_ms((int64_t)time(NULL) * 1000LL);
    if (today == 0) return ESP_ERR_INVALID_STATE;
    int64_t now_us = esp_timer_get_time();

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (s_calendar_loaded_day == today && s_trading_day_count > 0) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }
    if (s_calendar_attempt_day == today &&
        now_us - s_calendar_attempt_us < 600LL * 1000000LL) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_NOT_FINISHED;
    }
    s_calendar_attempt_day = today;
    s_calendar_attempt_us = now_us;
    xSemaphoreGive(s_lock);

    uint32_t days[TTR_THS_MAX_TRADING_DAYS] = { 0 };
    size_t day_count = 0;
    int64_t data_timestamp_ms = 0;
    esp_err_t err = ttr_ths_fetch_trading_days(days, TTR_THS_MAX_TRADING_DAYS,
                                               &day_count, &data_timestamp_ms);
    if (err != ESP_OK) return err;

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(250)) != pdTRUE) return ESP_ERR_TIMEOUT;
    memcpy(s_trading_days, days, day_count * sizeof(days[0]));
    s_trading_day_count = day_count;
    s_calendar_loaded_day = today;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

bool ttr_market_get_trade_clock(int64_t source_timestamp_ms,
                                   uint32_t *trade_day, uint32_t *timestamp)
{
    if (source_timestamp_ms <= 0 || !trade_day || !timestamp ||
        !ttr_time_is_valid() || !s_lock) return false;
    const int64_t now_ms = (int64_t)time(NULL) * 1000LL;
    const int64_t source_age_ms = now_ms - source_timestamp_ms;
    if (source_age_ms < 0 || source_age_ms > TTR_MARKET_STALE_AFTER_MS) return false;

    time_t source_seconds = (time_t)(source_timestamp_ms / 1000LL);
    time_t current_seconds = time(NULL);
    struct tm source_local, current_local;
    if (!localtime_r(&source_seconds, &source_local) ||
        !localtime_r(&current_seconds, &current_local)) return false;
    uint32_t day = (uint32_t)(source_local.tm_year + 1900) * 10000u +
                   (uint32_t)(source_local.tm_mon + 1) * 100u +
                   (uint32_t)source_local.tm_mday;
    uint32_t current_day = (uint32_t)(current_local.tm_year + 1900) * 10000u +
                           (uint32_t)(current_local.tm_mon + 1) * 100u +
                           (uint32_t)current_local.tm_mday;
    const int source_minutes = source_local.tm_hour * 60 + source_local.tm_min;
    const int current_minutes = current_local.tm_hour * 60 + current_local.tm_min;
    const bool source_in_session =
        (source_minutes >= 9 * 60 + 30 && source_minutes < 11 * 60 + 30) ||
        (source_minutes >= 13 * 60 && source_minutes < 14 * 60 + 57);
    const bool current_in_session =
        (current_minutes >= 9 * 60 + 30 && current_minutes < 11 * 60 + 30) ||
        (current_minutes >= 13 * 60 && current_minutes < 14 * 60 + 57);
    if (day != current_day || !source_in_session || !current_in_session) return false;

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    bool calendar_current = s_calendar_loaded_day == day;
    bool is_trading_day = calendar_current && calendar_contains_day_locked(day);
    xSemaphoreGive(s_lock);
    if (!is_trading_day) return false;

    *trade_day = day;
    *timestamp = (uint32_t)current_seconds;
    return true;
}

static void update_one_daily_history(const char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN],
                                     size_t count, int64_t snapshot_timestamp_ms)
{
    const uint32_t today = trade_day_from_ms(snapshot_timestamp_ms);
    if (today == 0 || count == 0 || !s_lock) return;
    const int64_t now_us = esp_timer_get_time();
    size_t selected_index = TTR_MAX_SYMBOLS;

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) return;
    for (size_t offset = 0; offset < count; ++offset) {
        size_t index = (s_history_cursor + offset) % count;
        if (s_history_loaded_day[index] == today) continue;
        if (s_history_attempt_day[index] == today &&
            now_us - s_history_attempt_us[index] < 3600LL * 1000000LL) continue;
        if (strcmp(s_watchlist[index], codes[index]) != 0) continue;
        selected_index = index;
        s_history_attempt_day[index] = today;
        s_history_attempt_us[index] = now_us;
        s_history_cursor = (index + 1) % count;
        break;
    }
    xSemaphoreGive(s_lock);
    if (selected_index >= count) return;

    ttr_ths_daily_bar_t bars[TTR_THS_MAX_DAILY_BARS] = { 0 };
    size_t bar_count = 0;
    int64_t history_timestamp_ms = 0;
    const int64_t lookback_ms = 90LL * 24LL * 60LL * 60LL * 1000LL;
    const int64_t start_ms = snapshot_timestamp_ms > lookback_ms
                           ? snapshot_timestamp_ms - lookback_ms : 0;
    esp_err_t err = ttr_ths_fetch_daily_bars(codes[selected_index], start_ms,
                                              snapshot_timestamp_ms, bars,
                                              TTR_THS_MAX_DAILY_BARS, &bar_count,
                                              &history_timestamp_ms);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "daily history %s failed: %s",
                 codes[selected_index], esp_err_to_name(err));
        return;
    }

    int64_t closes[TTR_THS_MAX_DAILY_BARS] = { 0 };
    size_t close_count = 0;
    for (size_t i = 0; i < bar_count; ++i) {
        /* Exclude today's still-forming daily candle from completed-day indicators. */
        if (trade_day_from_ms(bars[i].date_ms) >= today) continue;
        closes[close_count++] = bars[i].close_price_fen;
    }

    ttr_market_indicators_t indicators = {
        .source_timestamp_ms = history_timestamp_ms,
        .sample_count = close_count,
    };
    indicators.rsi_valid = ttr_calculate_rsi(closes, close_count, 14,
                                              &indicators.rsi14);
    indicators.macd_valid = ttr_calculate_macd(closes, close_count,
                                                &indicators.macd,
                                                &indicators.signal,
                                                &indicators.histogram);

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(250)) == pdTRUE) {
        if (selected_index < s_watchlist_count &&
            strcmp(s_watchlist[selected_index], codes[selected_index]) == 0) {
            s_indicators[selected_index] = indicators;
            s_history_loaded_day[selected_index] = today;
        }
        xSemaphoreGive(s_lock);
    }
}

void ttr_market_get_status(ttr_market_status_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s_lock || xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        out->state = TTR_MARKET_ERROR;
        out->last_error = ESP_ERR_TIMEOUT;
        return;
    }
    out->state = s_state;
    out->last_error = s_last_error;
    out->watchlist_count = s_watchlist_count;
    out->quote_count = s_quote_count;
    uint32_t calendar_day = s_calendar_loaded_day;
    size_t calendar_count = s_trading_day_count;
    int64_t newest_received_us = 0;
    int64_t newest_source_ms = 0;
    for (size_t i = 0; i < s_quote_count; ++i) {
        if (s_quotes[i].received_at_us > newest_received_us) {
            newest_received_us = s_quotes[i].received_at_us;
            newest_source_ms = s_quotes[i].source_timestamp_ms;
        }
    }
    xSemaphoreGive(s_lock);
    uint32_t today = trade_day_from_ms((int64_t)time(NULL) * 1000LL);
    out->calendar_ready = calendar_count > 0 && calendar_day == today && today != 0;
    if (newest_received_us > 0) {
        int64_t source_age_ms = newest_source_ms > 0
            ? (int64_t)time(NULL) * 1000LL - newest_source_ms
            : -1;
        out->quote_age_ms = source_age_ms >= 0 && source_age_ms <= UINT32_MAX
            ? (uint32_t)source_age_ms : 0;
        out->quote_stale = source_age_ms < 0 ||
                           source_age_ms > TTR_MARKET_STALE_AFTER_MS;
    }
}

static void market_task(void *arg)
{
    (void)arg;
    uint32_t failures = 0;
    while (s_running) {
        if (!ttrade_wifi_is_connected()) {
            set_state(TTR_MARKET_WAIT_WIFI, ESP_OK);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        if (!ttr_ths_api_has_key()) {
            set_state(TTR_MARKET_WAIT_KEY, ESP_OK);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }
        if (!ttr_time_is_valid()) {
            set_state(TTR_MARKET_SYNC_TIME, ESP_OK);
            esp_err_t time_err = ttr_time_ensure_synced(10000);
            if (time_err != ESP_OK) {
                set_state(TTR_MARKET_ERROR, time_err);
                ESP_LOGW(TAG, "SNTP time sync failed: %s", esp_err_to_name(time_err));
                vTaskDelay(pdMS_TO_TICKS(30000));
                continue;
            }
        }
        esp_err_t calendar_err = refresh_calendar_if_needed();
        if (calendar_err != ESP_OK && calendar_err != ESP_ERR_NOT_FINISHED) {
            ESP_LOGW(TAG, "trading calendar refresh failed: %s",
                     esp_err_to_name(calendar_err));
        }

        char local_codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
        size_t count = 0;
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            count = s_watchlist_count;
            memcpy(local_codes, s_watchlist, sizeof(local_codes));
            xSemaphoreGive(s_lock);
        }
        if (count == 0) {
            set_state(TTR_MARKET_WAIT_WATCHLIST, ESP_OK);
            vTaskDelay(pdMS_TO_TICKS(2000));
            continue;
        }

        const char *code_ptrs[TTR_MAX_SYMBOLS] = { 0 };
        for (size_t i = 0; i < count; ++i) code_ptrs[i] = local_codes[i];
        ttr_ths_quote_t fetched[TTR_MAX_SYMBOLS] = { 0 };
        size_t fetched_count = 0;
        int64_t source_timestamp_ms = 0;
        set_state(TTR_MARKET_FETCHING, ESP_OK);
        esp_err_t err = ttr_ths_fetch_snapshots(code_ptrs, count, fetched,
                                               TTR_MAX_SYMBOLS, &fetched_count,
                                               &source_timestamp_ms);
        if (err == ESP_OK && fetched_count > 0) {
            if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(250)) == pdTRUE) {
                const int64_t received = esp_timer_get_time();
                s_quote_count = fetched_count;
                for (size_t i = 0; i < fetched_count; ++i) {
                    s_quotes[i].quote = fetched[i];
                    s_quotes[i].source_timestamp_ms = source_timestamp_ms;
                    s_quotes[i].received_at_us = received;
                }
                s_state = TTR_MARKET_READY;
                s_last_error = ESP_OK;
                xSemaphoreGive(s_lock);
                update_one_daily_history(local_codes, count, (int64_t)time(NULL) * 1000LL);
            }
            failures = 0;
            vTaskDelay(pdMS_TO_TICKS(MARKET_REFRESH_SECONDS * 1000));
        } else {
            failures = failures < 4 ? failures + 1 : failures;
            uint32_t delay_seconds = MARKET_REFRESH_SECONDS << failures;
            if (delay_seconds > MARKET_MAX_BACKOFF_SECONDS)
                delay_seconds = MARKET_MAX_BACKOFF_SECONDS;
            set_state(TTR_MARKET_ERROR, err == ESP_OK ? ESP_ERR_NOT_FOUND : err);
            ESP_LOGW(TAG, "snapshot refresh failed: %s; retry in %u s",
                     esp_err_to_name(err), (unsigned)delay_seconds);
            vTaskDelay(pdMS_TO_TICKS(delay_seconds * 1000));
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t ttr_market_start(void)
{
    if (s_task) return ESP_ERR_INVALID_STATE;
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) return ESP_ERR_NO_MEM;
    }
    s_running = true;
    if (xTaskCreate(market_task, "ttrade_market", MARKET_TASK_STACK, NULL,
                    MARKET_TASK_PRIORITY, &s_task) != pdPASS) {
        s_running = false;
        s_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void ttr_market_stop(void)
{
    s_running = false;
    if (s_task) {
        /* The task is always in a bounded wait or one bounded HTTPS request. */
        for (unsigned i = 0; i < 50 && s_task; ++i)
            vTaskDelay(pdMS_TO_TICKS(100));
        if (s_task) {
            vTaskDelete(s_task);
            s_task = NULL;
        }
    }
    set_state(TTR_MARKET_STOPPED, ESP_OK);
}
