#include "ttrade_core.h"
#include <limits.h>
#include <string.h>

/* 校验 A 股六位数字代码，避免把不完整字符串写入固定长度记录。 */
static bool valid_code(const char *code)
{
    if (!code || strlen(code) != 6) return false;
    for (size_t i = 0; i < 6; ++i)
        if (code[i] < '0' || code[i] > '9') return false;
    return true;
}

/* 在账户自有数组中查找可修改持仓；返回指针仅在账户未被并发修改时有效。 */
static ttr_holding_t *find_mutable(ttr_account_t *account, const char *code)
{
    if (!account || !valid_code(code)) return NULL;
    for (size_t i = 0; i < account->holding_count; ++i)
        if (strcmp(account->holdings[i].code, code) == 0) return &account->holdings[i];
    return NULL;
}

const ttr_holding_t *ttr_find_holding(const ttr_account_t *account, const char *code)
{
    if (!account || !valid_code(code)) return NULL;
    for (size_t i = 0; i < account->holding_count; ++i)
        if (strcmp(account->holdings[i].code, code) == 0) return &account->holdings[i];
    return NULL;
}

/* 清空旧状态并设置现金、交易日及可配置费率；不执行任何持久化操作。 */
void ttr_account_init(ttr_account_t *account, int64_t initial_cash_fen,
                      uint32_t trade_day, const ttr_fee_config_t *fees)
{
    if (!account) return;
    memset(account, 0, sizeof(*account));
    account->cash_fen = initial_cash_fen < 0 ? 0 : initial_cash_fen;
    account->current_trade_day = trade_day;
    account->fees = fees ? *fees : (ttr_fee_config_t){
        .commission_bp = 3, .stamp_duty_bp = 5,
        .transfer_fee_ten_thousandths = 1, .minimum_commission_fen = 500
    };
}

/* 以整数分向上取整，避免浮点误差导致模拟费用低于费率。 */
static bool mul_div_ceil(int64_t value, uint32_t rate, uint32_t divisor, int64_t *out)
{
    if (!out || value < 0 || (rate && value > (INT64_MAX - divisor + 1) / rate))
        return false;
    *out = (value * rate + divisor - 1) / divisor;
    return true;
}

/* 估算佣金、过户费及卖出印花税；返回 -1 表示参数或溢出错误。 */
int64_t ttr_estimate_fee(const ttr_fee_config_t *fees, ttr_side_t side, int64_t amount_fen)
{
    if (!fees || amount_fen <= 0 || fees->minimum_commission_fen < 0 ||
        (side != TTR_BUY && side != TTR_SELL)) return -1;
    int64_t commission = 0, transfer = 0, stamp = 0;
    if (!mul_div_ceil(amount_fen, fees->commission_bp, 10000, &commission) ||
        !mul_div_ceil(amount_fen, fees->transfer_fee_ten_thousandths, 100000, &transfer))
        return -1;
    if (commission < fees->minimum_commission_fen) commission = fees->minimum_commission_fen;
    if (side == TTR_SELL &&
        !mul_div_ceil(amount_fen, fees->stamp_duty_bp, 10000, &stamp)) return -1;
    if (commission > INT64_MAX - transfer || commission + transfer > INT64_MAX - stamp)
        return -1;
    return commission + transfer + stamp;
}

/* 添加最多十只自选股的初始底仓；已有底仓默认在当前交易日可卖。 */
ttr_result_t ttr_add_holding(ttr_account_t *account, const char *code,
                             const char *name, int32_t shares, int64_t average_cost_fen)
{
    if (!account || !valid_code(code) || !name || shares < 0 || average_cost_fen < 0)
        return TTR_ERR_ARGUMENT;
    if (find_mutable(account, code)) return TTR_ERR_ARGUMENT;
    if (account->holding_count >= TTR_MAX_SYMBOLS) return TTR_ERR_CAPACITY;
    if (shares > 0 && average_cost_fen == 0) return TTR_ERR_ARGUMENT;
    ttr_holding_t *h = &account->holdings[account->holding_count++];
    memset(h, 0, sizeof(*h));
    memcpy(h->code, code, 7);
    strncpy(h->name, name, sizeof(h->name) - 1);
    h->total_shares = shares;
    h->sellable_shares = shares;
    h->average_cost_fen = average_cost_fen;
    return TTR_OK;
}

/* 更新已登记股票的行情快照；无效行情不覆盖上一笔有效数据。 */
ttr_result_t ttr_set_quote(ttr_account_t *account, const char *code,
                           int64_t last_price_fen, int64_t previous_close_fen,
                           int64_t turnover_fen, int64_t volume_shares)
{
    ttr_holding_t *h = find_mutable(account, code);
    if (!h) return TTR_ERR_NOT_FOUND;
    if (last_price_fen <= 0 || previous_close_fen < 0 ||
        turnover_fen < 0 || volume_shares < 0) return TTR_ERR_ARGUMENT;
    h->last_price_fen = last_price_fen;
    h->previous_close_fen = previous_close_fen;
    h->turnover_fen = turnover_fen;
    h->volume_shares = volume_shares;
    return TTR_OK;
}

/* 交易日推进时释放上一交易日买入的股份；不允许日期倒退。 */
ttr_result_t ttr_roll_trade_day(ttr_account_t *account, uint32_t new_trade_day)
{
    if (!account || new_trade_day == 0 || new_trade_day < account->current_trade_day)
        return TTR_ERR_ARGUMENT;
    if (new_trade_day == account->current_trade_day) return TTR_OK;
    for (size_t i = 0; i < account->holding_count; ++i) {
        ttr_holding_t *h = &account->holdings[i];
        if (h->bought_today_shares > INT32_MAX - h->sellable_shares)
            return TTR_ERR_OVERFLOW;
        h->sellable_shares += h->bought_today_shares;
        h->bought_today_shares = 0;
    }
    account->current_trade_day = new_trade_day;
    return TTR_OK;
}

/* 记录模拟成交并原子式更新现金/持仓；不连接券商，也不会发出真实委托。 */
ttr_result_t ttr_execute_trade(ttr_account_t *account, const char *code,
                               ttr_side_t side, int32_t shares,
                               int64_t price_fen, uint32_t timestamp)
{
    if (!account || !valid_code(code) || shares <= 0 || price_fen <= 0 ||
        (side != TTR_BUY && side != TTR_SELL)) return TTR_ERR_ARGUMENT;
    ttr_holding_t *h = find_mutable(account, code);
    if (!h) return TTR_ERR_NOT_FOUND;
    if (side == TTR_BUY && shares % 100 != 0) return TTR_ERR_LOT;
    if (side == TTR_SELL && shares > h->sellable_shares) return TTR_ERR_SHARES;
    if ((int64_t)shares > INT64_MAX / price_fen) return TTR_ERR_OVERFLOW;
    const int64_t amount = (int64_t)shares * price_fen;
    const int64_t fee = ttr_estimate_fee(&account->fees, side, amount);
    if (fee < 0 || amount > INT64_MAX - fee) return TTR_ERR_OVERFLOW;

    if (side == TTR_BUY) {
        if (account->cash_fen < amount + fee) return TTR_ERR_CASH;
        if (shares > INT32_MAX - h->total_shares ||
            shares > INT32_MAX - h->bought_today_shares) return TTR_ERR_OVERFLOW;
        if (h->total_shares > 0 &&
            h->average_cost_fen > (INT64_MAX - (amount + fee)) / h->total_shares)
            return TTR_ERR_OVERFLOW;
        const int64_t old_cost = h->average_cost_fen * h->total_shares;
        const int64_t new_total = (int64_t)h->total_shares + shares;
        h->average_cost_fen = (old_cost + amount + fee + new_total / 2) / new_total;
        h->total_shares += shares;
        h->bought_today_shares += shares;
        account->cash_fen -= amount + fee;
    } else {
        /* 极小卖单的最低佣金可能高于成交额；现金不足以补差额时拒绝成交。 */
        if (fee > amount && account->cash_fen < fee - amount) return TTR_ERR_CASH;
        const int64_t net_proceeds = amount - fee;
        if (net_proceeds > 0 && account->cash_fen > INT64_MAX - net_proceeds)
            return TTR_ERR_OVERFLOW;
        h->total_shares -= shares;
        h->sellable_shares -= shares;
        account->cash_fen += net_proceeds;
        if (h->total_shares == 0) h->average_cost_fen = 0;
    }

    ttr_trade_t *trade = &account->history[account->history_next];
    memset(trade, 0, sizeof(*trade));
    trade->trade_day = account->current_trade_day;
    trade->timestamp = timestamp;
    memcpy(trade->code, code, 7);
    trade->side = side;
    trade->shares = shares;
    trade->price_fen = price_fen;
    trade->amount_fen = amount;
    trade->fee_fen = fee;
    account->history_next = (account->history_next + 1) % TTR_HISTORY_CAPACITY;
    if (account->history_count < TTR_HISTORY_CAPACITY) account->history_count++;
    return TTR_OK;
}

/* 由成交额和成交量计算 VWAP，返回每股价格（分）。 */
bool ttr_calculate_vwap(int64_t turnover_fen, int64_t volume_shares, int64_t *vwap_fen)
{
    if (!vwap_fen || turnover_fen <= 0 || volume_shares <= 0) return false;
    if (turnover_fen > INT64_MAX - volume_shares / 2) return false;
    *vwap_fen = (turnover_fen + volume_shares / 2) / volume_shares;
    return *vwap_fen > 0;
}

/* Wilder RSI；样本不足或参数无效时返回 false，不伪造指标值。 */
bool ttr_calculate_rsi(const int64_t *prices_fen, size_t count, size_t period, double *rsi)
{
    if (!prices_fen || !rsi || period == 0 || count <= period) return false;
    for (size_t i = 0; i < count; ++i) if (prices_fen[i] <= 0) return false;
    double gains = 0.0, losses = 0.0;
    for (size_t i = 1; i <= period; ++i) {
        const double change = (double)prices_fen[i] - (double)prices_fen[i - 1];
        if (change > 0) gains += change; else losses -= change;
    }
    double avg_gain = gains / (double)period, avg_loss = losses / (double)period;
    for (size_t i = period + 1; i < count; ++i) {
        const double change = (double)(prices_fen[i] - prices_fen[i - 1]);
        avg_gain = (avg_gain * (double)(period - 1) + (change > 0 ? change : 0.0)) / (double)period;
        avg_loss = (avg_loss * (double)(period - 1) + (change < 0 ? -change : 0.0)) / (double)period;
    }
    *rsi = avg_loss == 0.0 ? (avg_gain == 0.0 ? 50.0 : 100.0)
                           : 100.0 - 100.0 / (1.0 + avg_gain / avg_loss);
    return true;
}

static double ema_step(double previous, double value, double alpha)
{
    return alpha * value + (1.0 - alpha) * previous;
}

/* 计算 MACD(12,26,9)，至少需要 35 个按时间排序的收盘价样本。 */
bool ttr_calculate_macd(const int64_t *prices_fen, size_t count,
                        double *macd, double *signal, double *histogram)
{
    if (!prices_fen || !macd || !signal || !histogram || count < 35) return false;
    for (size_t i = 0; i < count; ++i) if (prices_fen[i] <= 0) return false;
    double fast = (double)prices_fen[0], slow = fast, signal_line = 0.0;
    const double a12 = 2.0 / 13.0, a26 = 2.0 / 27.0, a9 = 2.0 / 10.0;
    for (size_t i = 1; i < count; ++i) {
        fast = ema_step(fast, (double)prices_fen[i], a12);
        slow = ema_step(slow, (double)prices_fen[i], a26);
        const double diff = fast - slow;
        if (i == 1) signal_line = diff;
        else signal_line = ema_step(signal_line, diff, a9);
    }
    *macd = fast - slow;
    *signal = signal_line;
    *histogram = 2.0 * (*macd - *signal);
    return true;
}
