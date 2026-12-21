#include "ttrade_app.h"

#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "demo_radio.h"
#include "ttrade_core.h"
#include "ttrade_key_input.h"
#include "ttrade_market.h"
#include "ttrade_storage.h"
#include "ttrade_ths_api.h"
#include "ttrade_watchlist_storage.h"
#include "ttrade_wifi.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <limits.h>

#define INPUT_QUEUE_DEPTH 8
#define INPUT_TASK_STACK 6144
#define DEFAULT_SIM_CASH_FEN 10000000LL /* CNY 100,000.00; simulation only */
#define UI_REFRESH_MS 1000

static const char *TAG = "ttrade_app";

typedef struct {
    bsp_btn_t button;
    bsp_btn_ev_t event;
} app_input_t;

static ttr_account_t s_account;
static SemaphoreHandle_t s_account_lock;
static QueueHandle_t s_input_queue;
static TaskHandle_t s_input_task;
static lv_obj_t *s_screen;
static lv_obj_t *s_status_label;
static lv_obj_t *s_quote_label;
static lv_obj_t *s_account_label;
static lv_obj_t *s_action_label;
static lv_obj_t *s_battery_label;
static bool s_account_ready;
static portMUX_TYPE s_ui_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_trade_page;
static ttr_side_t s_trade_side = TTR_BUY;
static int32_t s_trade_shares = 100;
static size_t s_selected;
static char s_notice[80];
static ttr_account_t s_account_backup;

static void money_text(char *out, size_t size, int64_t fen)
{
    if (fen < 0) fen = 0;
    snprintf(out, size, "%lld.%02lld", (long long)(fen / 100),
             (long long)(fen % 100));
}

static void build_ui(void)
{
    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(0x101820), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_screen, 0, 0);
    lv_obj_set_style_pad_all(s_screen, 0, 0);

    lv_obj_t *title = lv_label_create(s_screen);
    lv_label_set_text(title, "A-SHARE SIM TRADER");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0xF3F5F7), 0);
    lv_obj_set_pos(title, 10, 8);

    s_battery_label = lv_label_create(s_screen);
    lv_obj_set_style_text_font(s_battery_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_battery_label, lv_color_hex(0xA8C7D8), 0);
    lv_obj_align(s_battery_label, LV_ALIGN_TOP_RIGHT, -10, 12);

    s_status_label = lv_label_create(s_screen);
    lv_obj_set_width(s_status_label, 220);
    lv_obj_set_style_text_font(s_status_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_status_label, lv_color_hex(0x8FD3C8), 0);
    lv_obj_set_pos(s_status_label, 10, 38);

    lv_obj_t *quote_panel = lv_obj_create(s_screen);
    lv_obj_set_size(quote_panel, 224, 128);
    lv_obj_set_pos(quote_panel, 8, 64);
    lv_obj_set_style_bg_color(quote_panel, lv_color_hex(0x1C2A36), 0);
    lv_obj_set_style_border_color(quote_panel, lv_color_hex(0x355064), 0);
    lv_obj_set_style_radius(quote_panel, 8, 0);
    lv_obj_set_style_pad_all(quote_panel, 8, 0);

    s_quote_label = lv_label_create(quote_panel);
    lv_obj_set_width(s_quote_label, 204);
    lv_obj_set_style_text_font(s_quote_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_quote_label, lv_color_hex(0xF3F5F7), 0);
    lv_obj_set_pos(s_quote_label, 0, 0);
    lv_label_set_text(s_quote_label, "Waiting for watchlist...");

    lv_obj_t *account_panel = lv_obj_create(s_screen);
    lv_obj_set_size(account_panel, 224, 54);
    lv_obj_set_pos(account_panel, 8, 200);
    lv_obj_set_style_bg_color(account_panel, lv_color_hex(0x1C2A36), 0);
    lv_obj_set_style_border_color(account_panel, lv_color_hex(0x355064), 0);
    lv_obj_set_style_radius(account_panel, 8, 0);
    lv_obj_set_style_pad_all(account_panel, 7, 0);

    s_account_label = lv_label_create(account_panel);
    lv_obj_set_width(s_account_label, 208);
    lv_obj_set_style_text_font(s_account_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_account_label, lv_color_hex(0xD8E4EC), 0);
    lv_obj_set_pos(s_account_label, 0, 0);
    lv_label_set_text(s_account_label, "SIM ACCOUNT: loading...");

    s_action_label = lv_label_create(s_screen);
    lv_obj_set_width(s_action_label, 224);
    lv_obj_set_style_text_font(s_action_label, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(s_action_label, lv_color_hex(0xF4C66A), 0);
    lv_obj_set_pos(s_action_label, 10, 266);
    lv_label_set_text(s_action_label, "UP/DOWN: select   OK: trade");

    lv_screen_load(s_screen);
}

static void ui_refresh(lv_timer_t *timer)
{
    (void)timer;
    ttr_market_status_t market;
    ttr_market_get_status(&market);
    bool trade_page;
    ttr_side_t trade_side;
    int32_t trade_shares;
    size_t selected;
    char notice[sizeof(s_notice)];
    portENTER_CRITICAL(&s_ui_mux);
    trade_page = s_trade_page;
    trade_side = s_trade_side;
    trade_shares = s_trade_shares;
    selected = s_selected;
    memcpy(notice, s_notice, sizeof(notice));
    portEXIT_CRITICAL(&s_ui_mux);

    const char *wifi_text = "BLE SETUP";
    ttr_wifi_state_t wifi_state = ttrade_wifi_get_state();
    if (wifi_state == TTR_WIFI_CONNECTED) wifi_text = "WIFI OK";
    else if (wifi_state == TTR_WIFI_CONNECTING) wifi_text = "WIFI...";
    else if (wifi_state == TTR_WIFI_BLE_CONNECTED) wifi_text = "PHONE LINK";
    else if (wifi_state == TTR_WIFI_FAILED) wifi_text = "WIFI ERROR";

    const char *market_text = "MARKET WAIT";
    if (market.state == TTR_MARKET_WAIT_KEY) market_text = "KEY NEEDED";
    else if (market.state == TTR_MARKET_SYNC_TIME) market_text = "TIME SYNC";
    else if (market.state == TTR_MARKET_WAIT_WATCHLIST) market_text = "WATCHLIST";
    else if (market.state == TTR_MARKET_FETCHING) market_text = "FETCHING";
    else if (market.state == TTR_MARKET_READY)
        market_text = !market.calendar_ready ? "CAL WAIT" : (market.quote_stale ? "STALE" : "LIVE");
    else if (market.state == TTR_MARKET_ERROR) market_text = "MARKET ERROR";

    lv_label_set_text_fmt(s_status_label, "%s  |  %s", wifi_text, market_text);
    int battery = bsp_battery_soc();
    if (battery >= 0 && battery <= 100)
        lv_label_set_text_fmt(s_battery_label, "BAT %d%%", battery);
    else
        lv_label_set_text(s_battery_label, "BAT --");

    char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
    size_t code_count = 0;
    (void)ttr_market_get_watchlist(codes, &code_count);
    if (code_count == 0) {
        lv_label_set_text(s_quote_label,
            "NO WATCHLIST\nConnect USB serial and enter\ncomma-separated A-share codes.");
        lv_label_set_text(s_action_label, "Use BLUFI app to connect Wi-Fi");
        return;
    }
    if (selected >= code_count) {
        selected = 0;
        portENTER_CRITICAL(&s_ui_mux);
        s_selected = 0;
        portEXIT_CRITICAL(&s_ui_mux);
    }

    const char *selected_code = codes[selected];
    ttr_market_quote_t quote;
    esp_err_t quote_err = ttr_market_get_quote(selected_code, &quote);
    int64_t quote_age_ms = quote_err == ESP_OK && quote.source_timestamp_ms > 0
        ? (int64_t)time(NULL) * 1000LL - quote.source_timestamp_ms : -1;
    bool selected_quote_stale = quote_err != ESP_OK || quote_age_ms < 0 ||
                                quote_age_ms > TTR_MARKET_STALE_AFTER_MS;
    if (quote_err != ESP_OK) {
        lv_label_set_text_fmt(s_quote_label,
            "%s  (%u/%u)\nWaiting for live quote...\nCheck Wi-Fi, API key and market hours.",
            selected_code, (unsigned)(selected + 1), (unsigned)code_count);
    } else {
        char last[24], prev[24], vwap[24];
        money_text(last, sizeof(last), quote.quote.last_price_fen);
        money_text(prev, sizeof(prev), quote.quote.previous_close_fen);
        int64_t vwap_fen = 0;
        bool has_vwap = ttr_calculate_vwap(quote.quote.turnover_fen,
                                            quote.quote.volume_shares, &vwap_fen);
        if (has_vwap) money_text(vwap, sizeof(vwap), vwap_fen);
        else snprintf(vwap, sizeof(vwap), "--");
        char vwap_gap[16] = "--";
        if (has_vwap && vwap_fen > 0) {
            double gap_percent = ((double)quote.quote.last_price_fen -
                                  (double)vwap_fen) * 100.0 / (double)vwap_fen;
            snprintf(vwap_gap, sizeof(vwap_gap), "%+.2f%%", gap_percent);
        }
        ttr_market_indicators_t indicators = { 0 };
        (void)ttr_market_get_indicators(selected_code, &indicators);
        char rsi_text[12] = "--";
        char macd_text[16] = "--";
        if (indicators.rsi_valid)
            snprintf(rsi_text, sizeof(rsi_text), "%.1f", indicators.rsi14);
        if (indicators.macd_valid)
            snprintf(macd_text, sizeof(macd_text), "%.2f", indicators.histogram / 100.0);
        char age_text[12] = "--";
        if (quote_age_ms >= 0)
            snprintf(age_text, sizeof(age_text), "%us", (unsigned)(quote_age_ms / 1000));
        lv_label_set_text_fmt(s_quote_label,
            "%s  (%u/%u)\\nLAST  CNY %s\\nPREV  CNY %s\\nVWAP CNY %s GAP %s\\nD-RSI %s  D-MACD(H) %s\\nVOL %lld  AGE %s%s",
            selected_code, (unsigned)(selected + 1), (unsigned)code_count,
            last, prev, vwap, vwap_gap, rsi_text, macd_text,
            (long long)quote.quote.volume_shares,
            age_text, selected_quote_stale ? " STALE" : "");
    }

    ttr_fee_config_t fee_config = { 0 };
    bool account_snapshot_ok = false;
    if (s_account_ready && xSemaphoreTake(s_account_lock, pdMS_TO_TICKS(30)) == pdTRUE) {
        account_snapshot_ok = true;
        char cash[24];
        money_text(cash, sizeof(cash), s_account.cash_fen);
        fee_config = s_account.fees;
        const ttr_holding_t *holding = ttr_find_holding(&s_account, selected_code);
        int32_t total = holding ? holding->total_shares : 0;
        int32_t sellable = holding ? holding->sellable_shares : 0;
        lv_label_set_text_fmt(s_account_label,
            "CASH CNY %s\n%s  TOTAL %ld  SELLABLE %ld",
            cash, selected_code, (long)total, (long)sellable);
        xSemaphoreGive(s_account_lock);
    } else {
        lv_label_set_text(s_account_label, s_account_ready
            ? "SIM ACCOUNT BUSY" : "SIM ACCOUNT STORAGE ERROR");
    }

    if (trade_page) {
        if (!account_snapshot_ok) {
            lv_label_set_text(s_action_label, "Account unavailable; trading disabled");
        } else if (quote_err == ESP_OK && !selected_quote_stale) {
            int64_t fee = -1;
            if (trade_shares > 0 &&
                quote.quote.last_price_fen > 0 &&
                quote.quote.last_price_fen <= INT64_MAX / trade_shares) {
                int64_t amount = (int64_t)trade_shares * quote.quote.last_price_fen;
                fee = ttr_estimate_fee(&fee_config, trade_side, amount);
            }
            char fee_text[24];
            if (fee >= 0) money_text(fee_text, sizeof(fee_text), fee);
            else snprintf(fee_text, sizeof(fee_text), "--");
            if (notice[0]) {
                lv_label_set_text_fmt(s_action_label, "%s\n%s / HOLD OK",
                    notice, trade_side == TTR_BUY ? "BUY" : "SELL");
            } else {
                lv_label_set_text_fmt(s_action_label,
                    "%s %ld SH  FEE ~%s\nUP/DN QTY  OK SIDE\nHOLD DN ALL  HOLD OK TRADE",
                    trade_side == TTR_BUY ? "BUY" : "SELL",
                    (long)trade_shares, fee_text);
            }
        } else {
            lv_label_set_text(s_action_label, selected_quote_stale
                ? "Quote stale; trading disabled" : "No fresh quote; trading disabled");
        }
    } else if (notice[0]) {
        lv_label_set_text(s_action_label, notice);
    } else if (wifi_state != TTR_WIFI_CONNECTED) {
        lv_label_set_text(s_action_label, "Use BLUFI_FoloPassport to connect Wi-Fi");
    } else {
        lv_label_set_text(s_action_label, "UP/DOWN: select   OK: trade   HOLD UP: back");
    }
}

static void set_notice(const char *message)
{
    portENTER_CRITICAL(&s_ui_mux);
    snprintf(s_notice, sizeof(s_notice), "%s", message ? message : "");
    portEXIT_CRITICAL(&s_ui_mux);
}

static void trade_execute(void)
{
    char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
    size_t count = 0;
    if (ttr_market_get_watchlist(codes, &count) != ESP_OK || count == 0 ||
        s_selected >= count) {
        set_notice("Watchlist is empty");
        return;
    }
    ttr_market_quote_t quote;
    if (ttr_market_get_quote(codes[s_selected], &quote) != ESP_OK) {
        set_notice("No quote available");
        return;
    }
    int64_t source_age_ms = quote.source_timestamp_ms > 0
        ? (int64_t)time(NULL) * 1000LL - quote.source_timestamp_ms : -1;
    if (source_age_ms < 0 || source_age_ms > TTR_MARKET_STALE_AFTER_MS) {
        set_notice("Quote is stale; trade blocked");
        return;
    }
    if (quote.quote.volume_shares <= 0 || quote.quote.turnover_fen <= 0) {
        set_notice("No current turnover; trade blocked");
        return;
    }
    ttr_market_status_t market;
    ttr_market_get_status(&market);
    if (!market.calendar_ready) {
        set_notice("Trading calendar unavailable");
        return;
    }
    uint32_t trade_day = 0, timestamp = 0;
    if (!ttr_market_get_trade_clock(quote.source_timestamp_ms, &trade_day, &timestamp)) {
        set_notice("Outside verified A-share session");
        return;
    }
    if (!s_account_ready || xSemaphoreTake(s_account_lock, pdMS_TO_TICKS(250)) != pdTRUE) {
        set_notice("Account is unavailable");
        return;
    }

    s_account_backup = s_account;
    ttr_result_t result = ttr_roll_trade_day(&s_account, trade_day);
    ttr_holding_t const *holding = ttr_find_holding(&s_account, codes[s_selected]);
    if (result == TTR_OK && !holding && s_trade_side == TTR_BUY) {
        result = ttr_add_holding(&s_account, codes[s_selected], codes[s_selected], 0, 0);
    }
    if (result == TTR_OK) {
        result = ttr_execute_trade(&s_account, codes[s_selected], s_trade_side,
                                   s_trade_shares, quote.quote.last_price_fen,
                                   timestamp);
    }
    if (result == TTR_OK) {
        esp_err_t save_err = ttr_storage_save(&s_account);
        if (save_err != ESP_OK) {
            s_account = s_account_backup;
            portENTER_CRITICAL(&s_ui_mux);
            snprintf(s_notice, sizeof(s_notice), "Save failed: %s", esp_err_to_name(save_err));
            portEXIT_CRITICAL(&s_ui_mux);
        } else {
            portENTER_CRITICAL(&s_ui_mux);
            snprintf(s_notice, sizeof(s_notice), "%s %ld shares simulated",
                     s_trade_side == TTR_BUY ? "BUY" : "SELL", (long)s_trade_shares);
            s_trade_page = false;
            portEXIT_CRITICAL(&s_ui_mux);
        }
    } else {
        s_account = s_account_backup;
        portENTER_CRITICAL(&s_ui_mux);
        snprintf(s_notice, sizeof(s_notice), "Trade rejected (%d)", (int)result);
        portEXIT_CRITICAL(&s_ui_mux);
    }
    xSemaphoreGive(s_account_lock);
}

static void process_input(const app_input_t *input)
{
    if (input->event == BSP_BTN_LONG && input->button == BSP_BTN_UP) {
        portENTER_CRITICAL(&s_ui_mux);
        s_trade_page = false;
        portEXIT_CRITICAL(&s_ui_mux);
        return;
    }
    if (s_trade_page) {
        if (input->event == BSP_BTN_CLICK &&
            (input->button == BSP_BTN_UP || input->button == BSP_BTN_DOWN ||
             input->button == BSP_BTN_OK)) {
            portENTER_CRITICAL(&s_ui_mux);
            if (input->button == BSP_BTN_UP && s_trade_shares <= INT32_MAX - 100)
                s_trade_shares += 100;
            else if (input->button == BSP_BTN_DOWN && s_trade_shares > 100)
                s_trade_shares -= 100;
            else if (input->button == BSP_BTN_OK)
                s_trade_side = s_trade_side == TTR_BUY ? TTR_SELL : TTR_BUY;
            portEXIT_CRITICAL(&s_ui_mux);
        } else if (input->event == BSP_BTN_LONG && input->button == BSP_BTN_DOWN &&
                   s_trade_side == TTR_SELL) {
            char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
            size_t count = 0;
            if (ttr_market_get_watchlist(codes, &count) == ESP_OK &&
                s_selected < count && s_account_ready &&
                xSemaphoreTake(s_account_lock, pdMS_TO_TICKS(250)) == pdTRUE) {
                const ttr_holding_t *holding = ttr_find_holding(&s_account, codes[s_selected]);
                int32_t sellable = holding ? holding->sellable_shares : 0;
                xSemaphoreGive(s_account_lock);
                if (sellable > 0) {
                    portENTER_CRITICAL(&s_ui_mux);
                    s_trade_shares = sellable;
                    s_notice[0] = 0;
                    portEXIT_CRITICAL(&s_ui_mux);
                } else {
                    set_notice("No sellable shares");
                }
            } else {
                set_notice("Account unavailable");
            }
        } else if (input->event == BSP_BTN_LONG && input->button == BSP_BTN_OK) {
            trade_execute();
        }
        return;
    }

    if (input->event != BSP_BTN_CLICK) return;
    char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN] = { 0 };
    size_t count = 0;
    if (ttr_market_get_watchlist(codes, &count) != ESP_OK || count == 0) return;
    portENTER_CRITICAL(&s_ui_mux);
    if (input->button == BSP_BTN_UP) {
        s_selected = (s_selected + count - 1) % count;
    } else if (input->button == BSP_BTN_DOWN) {
        s_selected = (s_selected + 1) % count;
    } else if (input->button == BSP_BTN_OK) {
        s_trade_page = true;
        s_trade_side = TTR_BUY;
        s_trade_shares = 100;
        s_notice[0] = 0;
    }
    portEXIT_CRITICAL(&s_ui_mux);
}

static void input_task(void *arg)
{
    (void)arg;
    app_input_t input;
    for (;;) {
        if (xQueueReceive(s_input_queue, &input, portMAX_DELAY) == pdTRUE)
            process_input(&input);
    }
}

static void button_callback(bsp_btn_t button, bsp_btn_ev_t event, void *user)
{
    (void)user;
    if (!s_input_queue) return;
    app_input_t input = { .button = button, .event = event };
    (void)xQueueSend(s_input_queue, &input, 0);
}

esp_err_t ttrade_app_start(void)
{
    setenv("TZ", "CST-8", 1);
    tzset();

    bsp_i2c_init();
    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) return ESP_FAIL;
    bsp_display_backlight(100);
    (void)bsp_battery_init();

    esp_err_t err = demo_radio_nvs_prepare();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
        return err;
    }

    s_account_lock = xSemaphoreCreateMutex();
    if (!s_account_lock) return ESP_ERR_NO_MEM;
    err = ttr_storage_load(&s_account);
    if (err == ESP_ERR_NOT_FOUND) {
        ttr_account_init(&s_account, DEFAULT_SIM_CASH_FEN, 0, NULL);
        err = ttr_storage_save(&s_account);
    }
    s_account_ready = err == ESP_OK;
    if (!s_account_ready)
        ESP_LOGE(TAG, "Simulation account unavailable: %s", esp_err_to_name(err));

    s_input_queue = xQueueCreate(INPUT_QUEUE_DEPTH, sizeof(app_input_t));
    if (!s_input_queue) return ESP_ERR_NO_MEM;
    if (xTaskCreate(input_task, "ttrade_input", INPUT_TASK_STACK, NULL, 5,
                    &s_input_task) != pdPASS) return ESP_ERR_NO_MEM;
    err = bsp_button_init(button_callback, NULL);
    if (err != ESP_OK) ESP_LOGE(TAG, "Button init failed: %s", esp_err_to_name(err));

    if (bsp_lvgl_lock(1000)) {
        build_ui();
        (void)lv_timer_create(ui_refresh, UI_REFRESH_MS, NULL);
        bsp_lvgl_unlock();
    }

    err = ttrade_wifi_start();
    if (err != ESP_OK) ESP_LOGE(TAG, "BLUFI/Wi-Fi start failed: %s", esp_err_to_name(err));
    err = ttr_market_start();
    if (err != ESP_OK) ESP_LOGE(TAG, "Market worker start failed: %s", esp_err_to_name(err));
    err = ttrade_key_input_start();
    if (err != ESP_OK) ESP_LOGE(TAG, "Key input start failed: %s", esp_err_to_name(err));

    ESP_LOGI(TAG, "A-share T-trading simulator ready; no broker order path is linked");
    return ESP_OK;
}

esp_err_t ttrade_app_add_base_positions(const char codes[][TTR_CODE_LEN],
                                        const int32_t *shares,
                                        const int64_t *average_cost_fen,
                                        size_t count)
{
    if ((!codes && count) || (!shares && count) || (!average_cost_fen && count) ||
        count > TTR_MAX_SYMBOLS || !s_account_ready)
        return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(s_account_lock, pdMS_TO_TICKS(500)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    s_account_backup = s_account;
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < count; ++i) {
        if (shares[i] <= 0 || average_cost_fen[i] <= 0 ||
            ttr_add_holding(&s_account, codes[i], codes[i], shares[i],
                            average_cost_fen[i]) != TTR_OK) {
            err = ESP_ERR_INVALID_ARG;
            break;
        }
    }
    if (err == ESP_OK) err = ttr_storage_save(&s_account);
    if (err != ESP_OK) s_account = s_account_backup;
    xSemaphoreGive(s_account_lock);
    return err;
}

esp_err_t ttrade_app_validate_watchlist(const char *const *codes, size_t count)
{
    if ((!codes && count) || count > TTR_MAX_SYMBOLS || !s_account_ready)
        return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(s_account_lock, pdMS_TO_TICKS(250)) != pdTRUE)
        return ESP_ERR_TIMEOUT;
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < s_account.holding_count && err == ESP_OK; ++i) {
        const ttr_holding_t *holding = &s_account.holdings[i];
        if (holding->total_shares <= 0) continue;
        bool found = false;
        for (size_t j = 0; j < count; ++j) {
            if (codes[j] && strcmp(codes[j], holding->code) == 0) {
                found = true;
                break;
            }
        }
        if (!found) err = ESP_ERR_INVALID_STATE;
    }
    xSemaphoreGive(s_account_lock);
    return err;
}
