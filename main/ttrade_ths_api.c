#include "ttrade_ths_api.h"

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define THS_BASE_URL "https://fuyao.aicubes.cn"
#define THS_SNAPSHOT_PATH "/api/a-share/prices/snapshot"
#define THS_HTTP_TIMEOUT_MS 8000
#define THS_SNAPSHOT_RESPONSE_BYTES 4096
#define THS_DAILY_RESPONSE_BYTES 12288
#define THS_CALENDAR_RESPONSE_BYTES 16384

static const char *TAG = "ttrade_ths";
static char s_api_key[TTR_THS_API_KEY_MAX_LEN];
static bool s_api_key_set;
static portMUX_TYPE s_api_key_mux = portMUX_INITIALIZER_UNLOCKED;

typedef struct {
    char *body;
    size_t capacity;
    size_t used;
    bool overflow;
} response_buffer_t;

static response_buffer_t *response_create(size_t capacity)
{
    response_buffer_t *response = calloc(1, sizeof(*response));
    if (!response) return NULL;
    response->body = calloc(1, capacity + 1);
    if (!response->body) {
        response_destroy(response);
        return NULL;
    }
    response->capacity = capacity;
    return response;
}

static void response_destroy(response_buffer_t *response)
{
    if (!response) return;
    free(response->body);
    response_destroy(response);
}

static bool valid_code(const char *code)
{
    if (!code || strlen(code) != 6) return false;
    for (size_t i = 0; i < 6; ++i) {
        if (code[i] < '0' || code[i] > '9') return false;
    }
    return code[0] == '6' || code[0] == '0' || code[0] == '2' ||
           code[0] == '3' || code[0] == '4' || code[0] == '8';
}

static bool yuan_to_fen(const cJSON *value, int64_t *fen)
{
    if (!cJSON_IsNumber(value) || !fen) return false;
    const double amount = value->valuedouble;
    if (!isfinite(amount) || amount < 0.0 || amount > 9.0e13) return false;
    const double scaled = amount * 100.0;
    if (!isfinite(scaled) || scaled > 9.0e15) return false;
    *fen = (int64_t)llround(scaled);
    return true;
}

static bool number_to_nonnegative_i64(const cJSON *value, int64_t *out)
{
    if (!cJSON_IsNumber(value) || !out) return false;
    const double number = value->valuedouble;
    if (!isfinite(number) || number < 0.0 || number > 9.0e15) return false;
    *out = (int64_t)number;
    return true;
}

static esp_err_t http_event_handler(esp_http_client_event_t *event)
{
    response_buffer_t *response = (response_buffer_t *)event->user_data;
    if (!response) return ESP_OK;

    if (event->event_id == HTTP_EVENT_ON_DATA && event->data && event->data_len > 0) {
        const size_t incoming = (size_t)event->data_len;
        if (incoming > response->capacity - response->used) {
            response->overflow = true;
            return ESP_FAIL;
        }
        memcpy(response->body + response->used, event->data, incoming);
        response->used += incoming;
        response->body[response->used] = '\0';
    }
    return ESP_OK;
}

esp_err_t ttr_ths_api_set_key(const char *api_key)
{
    if (!api_key) return ESP_ERR_INVALID_ARG;
    const size_t length = strnlen(api_key, TTR_THS_API_KEY_MAX_LEN);
    if (length == 0 || length >= TTR_THS_API_KEY_MAX_LEN) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < length; ++i) {
        const unsigned char ch = (unsigned char)api_key[i];
        if (ch < 0x21 || ch > 0x7e) return ESP_ERR_INVALID_ARG;
    }

    portENTER_CRITICAL(&s_api_key_mux);
    memset(s_api_key, 0, sizeof(s_api_key));
    memcpy(s_api_key, api_key, length);
    s_api_key_set = true;
    portEXIT_CRITICAL(&s_api_key_mux);
    return ESP_OK;
}

void ttr_ths_api_clear_key(void)
{
    portENTER_CRITICAL(&s_api_key_mux);
    volatile char *p = s_api_key;
    for (size_t i = 0; i < sizeof(s_api_key); ++i) p[i] = 0;
    s_api_key_set = false;
    portEXIT_CRITICAL(&s_api_key_mux);
}

bool ttr_ths_api_has_key(void)
{
    portENTER_CRITICAL(&s_api_key_mux);
    bool configured = s_api_key_set;
    portEXIT_CRITICAL(&s_api_key_mux);
    return configured;
}

esp_err_t ttr_ths_fetch_snapshots(const char *const *codes, size_t code_count,
                                  ttr_ths_quote_t *quotes, size_t quote_capacity,
                                  size_t *quote_count, int64_t *data_timestamp_ms)
{
    if (!codes || !quotes || !quote_count || !data_timestamp_ms ||
        code_count == 0 || code_count > TTR_MAX_SYMBOLS || quote_capacity < code_count)
        return ESP_ERR_INVALID_ARG;
    *quote_count = 0;
    *data_timestamp_ms = 0;
    if (!ttr_ths_api_has_key()) return ESP_ERR_INVALID_STATE;

    char query_codes[TTR_MAX_SYMBOLS * 12] = { 0 };
    size_t query_used = 0;
    for (size_t i = 0; i < code_count; ++i) {
        if (!valid_code(codes[i])) return ESP_ERR_INVALID_ARG;
        for (size_t j = 0; j < i; ++j) {
            if (strcmp(codes[i], codes[j]) == 0) return ESP_ERR_INVALID_ARG;
        }
        const char *suffix = codes[i][0] == '6' ? ".SH" : ((codes[i][0] == '4' || codes[i][0] == '8') ? ".BJ" : ".SZ");
        const int written = snprintf(query_codes + query_used, sizeof(query_codes) - query_used,
                                     "%s%s%s", i ? "," : "", codes[i], suffix);
        if (written < 0 || (size_t)written >= sizeof(query_codes) - query_used)
            return ESP_ERR_INVALID_SIZE;
        query_used += (size_t)written;
    }

    char url[256];
    const int url_len = snprintf(url, sizeof(url), "%s%s?thscodes=%s",
                                 THS_BASE_URL, THS_SNAPSHOT_PATH, query_codes);
    if (url_len < 0 || (size_t)url_len >= sizeof(url)) return ESP_ERR_INVALID_SIZE;

    response_buffer_t *response = response_create(THS_SNAPSHOT_RESPONSE_BYTES);
    if (!response) return ESP_ERR_NO_MEM;
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = THS_HTTP_TIMEOUT_MS,
        .event_handler = http_event_handler,
        .user_data = response,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) { response_destroy(response); return ESP_ERR_NO_MEM; }

    char api_key[TTR_THS_API_KEY_MAX_LEN] = { 0 };
    portENTER_CRITICAL(&s_api_key_mux);
    bool key_configured = s_api_key_set;
    if (key_configured) memcpy(api_key, s_api_key, sizeof(api_key));
    portEXIT_CRITICAL(&s_api_key_mux);
    if (!key_configured) {
        esp_http_client_cleanup(client);
        response_destroy(response);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_http_client_set_header(client, "X-api-key", api_key);
    volatile char *key_wipe = api_key;
    for (size_t i = 0; i < sizeof(api_key); ++i) key_wipe[i] = 0;
    if (err == ESP_OK) err = esp_http_client_set_header(client, "Accept", "application/json");
    if (err == ESP_OK) err = esp_http_client_perform(client);

    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (response->overflow) {
        response_destroy(response);
        return ESP_ERR_INVALID_SIZE;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "HTTPS request failed: %s", esp_err_to_name(err));
        response_destroy(response);
        return err;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "HTTP status %d", status);
        response_destroy(response);
        return status == 429 ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }

    cJSON *root = cJSON_ParseWithLength(response->body, response->used);
    response_destroy(response);
    if (!root) return ESP_ERR_INVALID_RESPONSE;

    const cJSON *api_code = cJSON_GetObjectItemCaseSensitive(root, "code");
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    const cJSON *timestamp = cJSON_GetObjectItemCaseSensitive(data, "timestamp");
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(data, "item");
    int64_t api_timestamp = 0;
    bool timestamp_valid = cJSON_IsNull(timestamp) ||
                           number_to_nonnegative_i64(timestamp, &api_timestamp);
    bool valid = cJSON_IsNumber(api_code) && api_code->valueint == 0 &&
                 cJSON_IsArray(items) && timestamp_valid;
    if (!valid) {
        const cJSON *message = cJSON_GetObjectItemCaseSensitive(root, "message");
        if (cJSON_IsString(message)) {
            /* Do not log request headers, URLs with credentials, or raw response bodies. */
            ESP_LOGW(TAG, "Financial API rejected request (code=%d, message=%s)",
                     cJSON_IsNumber(api_code) ? api_code->valueint : -1,
                     message->valuestring);
        }
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    size_t parsed_count = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, items) {
        const cJSON *thscode = cJSON_GetObjectItemCaseSensitive(item, "thscode");
        const cJSON *last = cJSON_GetObjectItemCaseSensitive(item, "last_price");
        const cJSON *previous = cJSON_GetObjectItemCaseSensitive(item, "prev_price");
        const cJSON *turnover = cJSON_GetObjectItemCaseSensitive(item, "turnover");
        const cJSON *volume = cJSON_GetObjectItemCaseSensitive(item, "volume");
        if (!cJSON_IsString(thscode) || !last || !previous || !turnover || !volume) continue;

        const char *code = thscode->valuestring;
        if (strlen(code) != 9 || code[6] != '.') continue;
        bool requested = false;
        for (size_t i = 0; i < code_count; ++i) {
            const char expected_suffix = codes[i][0] == '6' ? 'H' :
                ((codes[i][0] == '4' || codes[i][0] == '8') ? 'J' : 'Z');
            const char expected_market = expected_suffix == 'J' ? 'B' : 'S';
            if (strncmp(code, codes[i], 6) == 0 &&
                code[7] == expected_market && code[8] == expected_suffix) {
                requested = true;
                break;
            }
        }
        if (!requested || parsed_count >= quote_capacity) continue;

        ttr_ths_quote_t quote = { 0 };
        memcpy(quote.code, code, 6);
        quote.code[6] = '\0';
        if (!yuan_to_fen(last, &quote.last_price_fen) ||
            !yuan_to_fen(previous, &quote.previous_close_fen) ||
            !yuan_to_fen(turnover, &quote.turnover_fen) ||
            !number_to_nonnegative_i64(volume, &quote.volume_shares) ||
            quote.last_price_fen <= 0) {
            continue;
        }
        quotes[parsed_count++] = quote;
    }

    cJSON_Delete(root);
    *quote_count = parsed_count;
    *data_timestamp_ms = api_timestamp;
    return parsed_count > 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t ttr_ths_fetch_daily_bars(const char *code, int64_t start_ms, int64_t end_ms,
                                   ttr_ths_daily_bar_t *bars, size_t bar_capacity,
                                   size_t *bar_count, int64_t *data_timestamp_ms)
{
    if (!valid_code(code) || !bars || bar_capacity == 0 ||
        bar_capacity > TTR_THS_MAX_DAILY_BARS || !bar_count ||
        !data_timestamp_ms || start_ms < 0 || end_ms <= start_ms ||
        end_ms - start_ms > 10LL * 366LL * 24LL * 60LL * 60LL * 1000LL)
        return ESP_ERR_INVALID_ARG;
    *bar_count = 0;
    *data_timestamp_ms = 0;
    if (!ttr_ths_api_has_key()) return ESP_ERR_INVALID_STATE;

    const char *suffix = code[0] == '6' ? ".SH" :
                         ((code[0] == '4' || code[0] == '8') ? ".BJ" : ".SZ");
    char thscode[10];
    int code_len = snprintf(thscode, sizeof(thscode), "%s%s", code, suffix);
    if (code_len < 0 || (size_t)code_len >= sizeof(thscode)) return ESP_ERR_INVALID_SIZE;

    char url[512];
    int url_len = snprintf(url, sizeof(url),
        "%s/api/a-share/prices/historical?thscode=%s&interval=1d&start=%lld&end=%lld&adjust=forward",
        THS_BASE_URL, thscode, (long long)start_ms, (long long)end_ms);
    if (url_len < 0 || (size_t)url_len >= sizeof(url)) return ESP_ERR_INVALID_SIZE;

    response_buffer_t *response = response_create(THS_DAILY_RESPONSE_BYTES);
    if (!response) return ESP_ERR_NO_MEM;
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = THS_HTTP_TIMEOUT_MS,
        .event_handler = http_event_handler,
        .user_data = response,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        response_destroy(response);
        return ESP_ERR_NO_MEM;
    }

    char api_key[TTR_THS_API_KEY_MAX_LEN] = { 0 };
    portENTER_CRITICAL(&s_api_key_mux);
    bool key_configured = s_api_key_set;
    if (key_configured) memcpy(api_key, s_api_key, sizeof(api_key));
    portEXIT_CRITICAL(&s_api_key_mux);
    if (!key_configured) {
        esp_http_client_cleanup(client);
        response_destroy(response);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_http_client_set_header(client, "X-api-key", api_key);
    volatile char *key_wipe = api_key;
    for (size_t i = 0; i < sizeof(api_key); ++i) key_wipe[i] = 0;
    if (err == ESP_OK) err = esp_http_client_set_header(client, "Accept", "application/json");
    if (err == ESP_OK) err = esp_http_client_perform(client);

    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (response->overflow) {
        response_destroy(response);
        return ESP_ERR_INVALID_SIZE;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Historical HTTPS request failed: %s", esp_err_to_name(err));
        response_destroy(response);
        return err;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "Historical HTTP status %d", status);
        response_destroy(response);
        return status == 429 ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }

    cJSON *root = cJSON_ParseWithLength(response->body, response->used);
    response_destroy(response);
    if (!root) return ESP_ERR_INVALID_RESPONSE;

    const cJSON *api_code = cJSON_GetObjectItemCaseSensitive(root, "code");
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    const cJSON *timestamp = cJSON_GetObjectItemCaseSensitive(data, "timestamp");
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(data, "item");
    int64_t api_timestamp = 0;
    bool timestamp_valid = cJSON_IsNull(timestamp) ||
                           number_to_nonnegative_i64(timestamp, &api_timestamp);
    bool valid = cJSON_IsNumber(api_code) && api_code->valueint == 0 &&
                 cJSON_IsArray(items) && timestamp_valid;
    if (!valid) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    size_t parsed = 0;
    int64_t previous_date_ms = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, items) {
        const cJSON *date = cJSON_GetObjectItemCaseSensitive(item, "date_ms");
        const cJSON *close = cJSON_GetObjectItemCaseSensitive(item, "close_price");
        int64_t date_ms = 0, close_fen = 0;
        if (!number_to_nonnegative_i64(date, &date_ms) ||
            !yuan_to_fen(close, &close_fen) || close_fen <= 0 ||
            (previous_date_ms > 0 && date_ms <= previous_date_ms)) continue;
        previous_date_ms = date_ms;

        ttr_ths_daily_bar_t bar = { .date_ms = date_ms,
                                    .close_price_fen = close_fen };
        if (parsed < bar_capacity) {
            bars[parsed++] = bar;
        } else {
            memmove(bars, bars + 1, (bar_capacity - 1) * sizeof(*bars));
            bars[bar_capacity - 1] = bar;
        }
    }

    cJSON_Delete(root);
    *bar_count = parsed;
    *data_timestamp_ms = api_timestamp;
    return parsed > 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t ttr_ths_fetch_trading_days(uint32_t *days, size_t day_capacity,
                                     size_t *day_count, int64_t *data_timestamp_ms)
{
    if (!days || day_capacity == 0 || day_capacity > TTR_THS_MAX_TRADING_DAYS ||
        !day_count || !data_timestamp_ms) return ESP_ERR_INVALID_ARG;
    *day_count = 0;
    *data_timestamp_ms = 0;
    if (!ttr_ths_api_has_key()) return ESP_ERR_INVALID_STATE;

    char url[160];
    snprintf(url, sizeof(url), "%s/api/a-share/calendar/trading-days", THS_BASE_URL);
    response_buffer_t *response = response_create(THS_CALENDAR_RESPONSE_BYTES);
    if (!response) return ESP_ERR_NO_MEM;
    esp_http_client_config_t config = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = THS_HTTP_TIMEOUT_MS,
        .event_handler = http_event_handler,
        .user_data = response,
        .buffer_size = 1024,
        .buffer_size_tx = 512,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .keep_alive_enable = false,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) {
        response_destroy(response);
        return ESP_ERR_NO_MEM;
    }

    char api_key[TTR_THS_API_KEY_MAX_LEN] = { 0 };
    portENTER_CRITICAL(&s_api_key_mux);
    bool key_configured = s_api_key_set;
    if (key_configured) memcpy(api_key, s_api_key, sizeof(api_key));
    portEXIT_CRITICAL(&s_api_key_mux);
    if (!key_configured) {
        esp_http_client_cleanup(client);
        response_destroy(response);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_http_client_set_header(client, "X-api-key", api_key);
    volatile char *key_wipe = api_key;
    for (size_t i = 0; i < sizeof(api_key); ++i) key_wipe[i] = 0;
    if (err == ESP_OK) err = esp_http_client_set_header(client, "Accept", "application/json");
    if (err == ESP_OK) err = esp_http_client_perform(client);

    const int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);
    if (response->overflow) {
        response_destroy(response);
        return ESP_ERR_INVALID_SIZE;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Trading-calendar HTTPS request failed: %s", esp_err_to_name(err));
        response_destroy(response);
        return err;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "Trading-calendar HTTP status %d", status);
        response_destroy(response);
        return status == 429 ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }

    cJSON *root = cJSON_ParseWithLength(response->body, response->used);
    response_destroy(response);
    if (!root) return ESP_ERR_INVALID_RESPONSE;
    const cJSON *api_code = cJSON_GetObjectItemCaseSensitive(root, "code");
    const cJSON *data = cJSON_GetObjectItemCaseSensitive(root, "data");
    const cJSON *timestamp = cJSON_GetObjectItemCaseSensitive(data, "timestamp");
    const cJSON *items = cJSON_GetObjectItemCaseSensitive(data, "item");
    int64_t api_timestamp = 0;
    bool valid = cJSON_IsNumber(api_code) && api_code->valueint == 0 &&
                 number_to_nonnegative_i64(timestamp, &api_timestamp) &&
                 cJSON_IsArray(items);
    if (!valid) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_RESPONSE;
    }

    size_t parsed = 0;
    uint32_t previous_day = 0;
    const cJSON *item = NULL;
    cJSON_ArrayForEach(item, items) {
        const cJSON *date = cJSON_GetObjectItemCaseSensitive(item, "date");
        if (!cJSON_IsString(date) || strlen(date->valuestring) != 8) continue;
        uint32_t day = 0;
        bool date_valid = true;
        for (size_t i = 0; i < 8; ++i) {
            char ch = date->valuestring[i];
            if (ch < '0' || ch > '9') { date_valid = false; break; }
            day = day * 10u + (uint32_t)(ch - '0');
        }
        if (!date_valid || day <= previous_day) continue;
        previous_day = day;
        if (parsed < day_capacity) {
            days[parsed++] = day;
        } else {
            memmove(days, days + 1, (day_capacity - 1) * sizeof(*days));
            days[day_capacity - 1] = day;
        }
    }

    cJSON_Delete(root);
    *day_count = parsed;
    *data_timestamp_ms = api_timestamp;
    return parsed > 0 ? ESP_OK : ESP_ERR_NOT_FOUND;
}
