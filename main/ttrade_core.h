#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TTR_MAX_SYMBOLS 10
#define TTR_HISTORY_CAPACITY 64
#define TTR_CODE_LEN 7
#define TTR_NAME_LEN 24

typedef enum { TTR_BUY = 1, TTR_SELL = 2 } ttr_side_t;
typedef enum {
    TTR_OK = 0, TTR_ERR_ARGUMENT, TTR_ERR_NOT_FOUND, TTR_ERR_CAPACITY,
    TTR_ERR_CASH, TTR_ERR_SHARES, TTR_ERR_LOT, TTR_ERR_OVERFLOW
} ttr_result_t;

typedef struct {
    uint16_t commission_bp; /* 万分比：3 = 0.03% */
    uint16_t stamp_duty_bp; /* 卖出印花税万分比：5 = 0.05% */
    uint16_t transfer_fee_ten_thousandths; /* 十万分比：1 = 0.001% */
    int64_t minimum_commission_fen;
} ttr_fee_config_t;

typedef struct {
    char code[TTR_CODE_LEN];
    char name[TTR_NAME_LEN];
    int32_t total_shares;
    int32_t sellable_shares;
    int32_t bought_today_shares;
    int64_t average_cost_fen;
    int64_t last_price_fen;
    int64_t previous_close_fen;
    int64_t turnover_fen;
    int64_t volume_shares;
} ttr_holding_t;

typedef struct {
    uint32_t trade_day; /* YYYYMMDD */
    uint32_t timestamp;
    char code[TTR_CODE_LEN];
    ttr_side_t side;
    int32_t shares;
    int64_t price_fen;
    int64_t amount_fen;
    int64_t fee_fen;
} ttr_trade_t;

typedef struct {
    int64_t cash_fen;
    uint32_t current_trade_day;
    ttr_fee_config_t fees;
    ttr_holding_t holdings[TTR_MAX_SYMBOLS];
    size_t holding_count;
    ttr_trade_t history[TTR_HISTORY_CAPACITY];
    size_t history_count;
    size_t history_next;
} ttr_account_t;

/* 初始化模拟账户；fees 为 NULL 时使用示例费率，调用者可按券商实际费率调整。 */
void ttr_account_init(ttr_account_t *account, int64_t initial_cash_fen,
                      uint32_t trade_day, const ttr_fee_config_t *fees);
/* 添加已有底仓；初始股份视为可卖，average_cost_fen 是每股成本（分）。 */
ttr_result_t ttr_add_holding(ttr_account_t *account, const char *code,
                             const char *name, int32_t shares, int64_t average_cost_fen);
/* 更新单只股票最新行情，所有金额均以分为单位。 */
ttr_result_t ttr_set_quote(ttr_account_t *account, const char *code,
                           int64_t last_price_fen, int64_t previous_close_fen,
                           int64_t turnover_fen, int64_t volume_shares);
/* 跨到新的交易日时，将前一交易日买入的股份转为可卖股份。 */
ttr_result_t ttr_roll_trade_day(ttr_account_t *account, uint32_t new_trade_day);
/* 模拟成交；买入必须为 100 股整数倍，当日买入的股份不可当日卖出。 */
ttr_result_t ttr_execute_trade(ttr_account_t *account, const char *code,
                               ttr_side_t side, int32_t shares,
                               int64_t price_fen, uint32_t timestamp);
int64_t ttr_estimate_fee(const ttr_fee_config_t *fees, ttr_side_t side, int64_t amount_fen);
const ttr_holding_t *ttr_find_holding(const ttr_account_t *account, const char *code);

/* 指标输入为按时间从旧到新排列的正价格样本。 */
bool ttr_calculate_vwap(int64_t turnover_fen, int64_t volume_shares, int64_t *vwap_fen);
bool ttr_calculate_rsi(const int64_t *prices_fen, size_t count, size_t period, double *rsi);
bool ttr_calculate_macd(const int64_t *prices_fen, size_t count,
                        double *macd, double *signal, double *histogram);
