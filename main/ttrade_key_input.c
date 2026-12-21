#include "ttrade_key_input.h"

#include "ttrade_market.h"
#include "ttrade_app.h"
#include "ttrade_ths_api.h"
#include "ttrade_watchlist_storage.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>

#define KEY_INPUT_STACK 6144
#define KEY_INPUT_MAX (TTR_THS_API_KEY_MAX_LEN - 1)
#define WATCHLIST_INPUT_MAX 127
#define BASE_POSITIONS_INPUT_MAX 319

static const char *TAG = "ttrade_key_input";
static TaskHandle_t s_task;

static void wipe(char *buffer, size_t length)
{
    volatile char *p = buffer;
    for (size_t i = 0; i < length; ++i) p[i] = 0;
}

/* Reads one line without echoing input bytes. */
static bool read_hidden_line(char *buffer, size_t capacity, bool printable_only,
                             bool *overflow)
{
    size_t used = 0;
    *overflow = false;
    memset(buffer, 0, capacity);
    for (;;) {
        int ch = fgetc(stdin);
        if (ch == EOF) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (ch == '\r') continue;
        if (ch == '\n') break;
        if (ch == 0x08 || ch == 0x7f) {
            if (used > 0) buffer[--used] = 0;
            continue;
        }
        if (ch < 0x20 || ch > 0x7e) {
            if (printable_only) continue;
            *overflow = true;
            continue;
        }
        if (used + 1 >= capacity) {
            *overflow = true;
            continue;
        }
        buffer[used++] = (char)ch;
    }
    buffer[used] = 0;
    return used > 0;
}

static bool parse_watchlist(const char *line,
                            char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN],
                            size_t *count)
{
    char copy[WATCHLIST_INPUT_MAX + 1];
    if (!line || !count || strnlen(line, sizeof(copy)) >= sizeof(copy)) return false;
    memset(codes, 0, TTR_MAX_SYMBOLS * TTR_CODE_LEN);
    memcpy(copy, line, strlen(line) + 1);
    *count = 0;
    char *save = NULL;
    for (char *token = strtok_r(copy, ",; ", &save); token;
         token = strtok_r(NULL, ",; ", &save)) {
        if (*count >= TTR_MAX_SYMBOLS || strlen(token) != 6) return false;
        for (size_t i = 0; i < 6; ++i)
            if (token[i] < '0' || token[i] > '9') return false;
        if (token[0] != '6' && token[0] != '0' && token[0] != '2' && token[0] != '3' && token[0] != '4' && token[0] != '8')
            return false;
        for (size_t i = 0; i < *count; ++i)
            if (strncmp(codes[i], token, 6) == 0) return false;
        memcpy(codes[*count], token, 6);
        ++(*count);
    }
    return *count > 0;
}

static void configure_watchlist(void)
{
    char saved[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
    size_t saved_count = 0;
    esp_err_t load_err = ttrade_watchlist_load(saved, &saved_count);
    if (load_err == ESP_OK) {
        const char *saved_ptrs[TTR_MAX_SYMBOLS] = { 0 };
        for (size_t i = 0; i < saved_count; ++i) saved_ptrs[i] = saved[i];
        (void)ttr_market_set_watchlist(saved_ptrs, saved_count);
        printf("[TTR] Loaded %u saved symbols.\r\n", (unsigned)saved_count);
    } else if (load_err != ESP_ERR_NOT_FOUND) {
        printf("[TTR] Saved watchlist is invalid (%s); enter a replacement.\r\n",
               esp_err_to_name(load_err));
    }

    char line[WATCHLIST_INPUT_MAX + 1] = { 0 };
    for (;;) {
        bool overflow = false;
        if (saved_count > 0) {
            printf("[TTR] Enter comma-separated A-share codes to replace watchlist, "
                   "or press Enter to keep saved list (max 10):\r\n> ");
        } else {
            printf("[TTR] Enter comma-separated A-share codes (max 10), e.g. "
                   "600519,000001,300750:\r\n> ");
        }
        fflush(stdout);
        bool has_input = read_hidden_line(line, sizeof(line), false, &overflow);
        if (!has_input && !overflow && saved_count > 0) break;
        if (overflow) {
            printf("[TTR] Input too long or contains unsupported characters. Try again.\r\n");
            continue;
        }

        char next[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
        size_t count = 0;
        if (!parse_watchlist(line, next, &count)) {
            printf("[TTR] Invalid list. Use 6-digit A-share codes separated by commas.\r\n");
            continue;
        }
        const char *next_ptrs[TTR_MAX_SYMBOLS] = { 0 };
        for (size_t i = 0; i < count; ++i) next_ptrs[i] = next[i];
        esp_err_t err = ttrade_app_validate_watchlist(next_ptrs, count);
        if (err == ESP_OK) err = ttrade_watchlist_save(next, count);
        if (err == ESP_OK) err = ttr_market_set_watchlist(next_ptrs, count);
        if (err == ESP_OK) {
            printf("[TTR] Watchlist saved (%u symbols).\r\n", (unsigned)count);
            break;
        }
        printf("[TTR] Could not save watchlist: %s\r\n", esp_err_to_name(err));
    }
    wipe(line, sizeof(line));
    wipe(saved, sizeof(saved));
}

static bool parse_positive_long(const char *text, int32_t *value)
{
    if (!text || !*text || !value) return false;
    long parsed = 0;
    for (const char *p = text; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        if (parsed > (INT32_MAX - (*p - '0')) / 10) return false;
        parsed = parsed * 10 + (*p - '0');
    }
    if (parsed <= 0) return false;
    *value = (int32_t)parsed;
    return true;
}

static bool parse_yuan_fen(const char *text, int64_t *fen)
{
    if (!text || !*text || !fen) return false;
    int64_t whole = 0;
    *fen = 0;
    int decimals = 0;
    bool dot = false;
    for (const char *p = text; *p; ++p) {
        if (*p == '.' && !dot) { dot = true; continue; }
        if (*p < '0' || *p > '9') return false;
        if (!dot) {
            if (whole > (INT64_MAX / 100 - (*p - '0')) / 10) return false;
            whole = whole * 10 + (*p - '0');
        } else {
            if (decimals >= 2) return false;
            *fen = decimals == 0 ? (*p - '0') * 10 : *fen + (*p - '0');
            ++decimals;
        }
    }
    if (whole <= 0 || (dot && decimals == 0)) return false;
    int64_t cents = decimals == 0 ? 0 : *fen;
    if (whole > (INT64_MAX - cents) / 100) return false;
    *fen = whole * 100 + cents;
    return *fen > 0;
}

static void configure_base_positions(void)
{
    char line[BASE_POSITIONS_INPUT_MAX + 1] = { 0 };
    for (;;) {
        bool overflow = false;
        printf("[TTR] Optional initial base positions: code:shares:avgCostYuan;...\r\n");
        printf("      Example: 600519:100:1500.00;000001:200:12.34\r\n");
        printf("      Press Enter to skip.\r\n> ");
        fflush(stdout);
        bool has_input = read_hidden_line(line, sizeof(line), false, &overflow);
        if (!has_input && !overflow) break;
        if (overflow) {
            printf("[TTR] Input too long or contains unsupported characters. Try again.\r\n");
            continue;
        }

        char copy[BASE_POSITIONS_INPUT_MAX + 1];
        memcpy(copy, line, strlen(line) + 1);
        char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
        int32_t shares[TTR_MAX_SYMBOLS] = { 0 };
        int64_t costs[TTR_MAX_SYMBOLS] = { 0 };
        size_t count = 0;
        bool valid = true;
        char *save = NULL;
        for (char *token = strtok_r(copy, ";", &save); token;
             token = strtok_r(NULL, ";", &save)) {
            if (count >= TTR_MAX_SYMBOLS) { valid = false; break; }
            char *first = strchr(token, ':');
            char *second = first ? strchr(first + 1, ':') : NULL;
            if (!first || !second || strchr(second + 1, ':')) { valid = false; break; }
            *first++ = 0;
            *second++ = 0;
            if (strlen(token) != 6) { valid = false; break; }
            for (size_t i = 0; i < 6; ++i)
                if (token[i] < '0' || token[i] > '9') valid = false;
            if (!valid || (token[0] != '6' && token[0] != '0' &&
                           token[0] != '2' && token[0] != '3' && token[0] != '4' && token[0] != '8')) { valid = false; break; }
            if (!parse_positive_long(first, &shares[count]) ||
                !parse_yuan_fen(second, &costs[count])) { valid = false; break; }
            memcpy(codes[count], token, 7);
            ++count;
        }
        if (valid && count > 0) {
            char watchlist[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
            size_t watchlist_count = 0;
            if (ttr_market_get_watchlist(watchlist, &watchlist_count) != ESP_OK) valid = false;
            for (size_t i = 0; valid && i < count; ++i) {
                bool listed = false;
                for (size_t j = 0; j < watchlist_count; ++j)
                    if (strcmp(codes[i], watchlist[j]) == 0) listed = true;
                if (!listed) valid = false;
            }
        }
        if (valid && count > 0) {
            esp_err_t err = ttrade_app_add_base_positions(codes, shares, costs, count);
            if (err == ESP_OK) {
                printf("[TTR] %u base positions saved.\r\n", (unsigned)count);
                break;
            }
            printf("[TTR] Could not save base positions: %s (check duplicates/capacity).\r\n",
                   esp_err_to_name(err));
        } else {
            printf("[TTR] Invalid base-position list. No changes were saved.\r\n");
        }
    }
    wipe(line, sizeof(line));
}

static void key_input_task(void *arg)
{
    (void)arg;
    char key[TTR_THS_API_KEY_MAX_LEN] = { 0 };

    for (;;) {
        printf("\r\n[THS] Enter Financial API key (input is not echoed):\r\n> ");
        fflush(stdout);
        bool overflow = false;
        bool has_input = read_hidden_line(key, sizeof(key), true, &overflow);
        if (overflow || !has_input) {
            wipe(key, sizeof(key));
            printf("[THS] Invalid key length. Try again.\r\n");
            continue;
        }

        esp_err_t err = ttr_ths_api_set_key(key);
        wipe(key, sizeof(key));
        if (err == ESP_OK) {
            printf("[THS] API key loaded into RAM; remote authentication is checked on the first request.\r\n");
            ESP_LOGI(TAG, "Financial API key configured in RAM");
            configure_watchlist();
            configure_base_positions();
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
