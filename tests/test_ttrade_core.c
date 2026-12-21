#include "ttrade_core.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
    const ttr_fee_config_t fees = { .commission_bp=3, .stamp_duty_bp=5,
        .transfer_fee_ten_thousandths=1, .minimum_commission_fen=500 };
    ttr_account_t account;
    ttr_account_init(&account, 10000000, 20261221, &fees);
    assert(ttr_add_holding(&account, "600000", "Pudong Bank", 500, 1000) == TTR_OK);
    assert(ttr_execute_trade(&account, "600000", TTR_SELL, 100, 1100, 1) == TTR_OK);
    assert(ttr_find_holding(&account, "600000")->sellable_shares == 400);
    assert(ttr_execute_trade(&account, "600000", TTR_BUY, 100, 1050, 2) == TTR_OK);
    const ttr_holding_t *holding = ttr_find_holding(&account, "600000");
    assert(holding->total_shares == 500 && holding->sellable_shares == 400);
    assert(holding->bought_today_shares == 100);
    assert(ttr_execute_trade(&account, "600000", TTR_SELL, 500, 1060, 3) == TTR_ERR_SHARES);
    assert(ttr_execute_trade(&account, "600000", TTR_BUY, 50, 1060, 4) == TTR_ERR_LOT);
    assert(ttr_roll_trade_day(&account, 20261222) == TTR_OK);
    holding = ttr_find_holding(&account, "600000");
    assert(holding->sellable_shares == 500 && holding->bought_today_shares == 0);
    assert(ttr_execute_trade(&account, "600000", TTR_SELL, 500, 1060, 5) == TTR_OK);
    assert(ttr_find_holding(&account, "600000")->total_shares == 0);
    assert(account.history_count == 3);
    assert(ttr_estimate_fee(&fees, TTR_BUY, 100000) >= 500);
    int64_t vwap = 0;
    assert(ttr_calculate_vwap(120000, 100, &vwap) && vwap == 1200);
    assert(!ttr_calculate_vwap(0, 0, &vwap));
    const int64_t rising[] = {100,101,102,103,104,105,106,107,108,109,110,111,112,113,114};
    double rsi = 0;
    assert(ttr_calculate_rsi(rising, 15, 14, &rsi) && rsi == 100.0);
    double macd, signal, histogram;
    int64_t prices[40];
    for (int i = 0; i < 40; ++i) prices[i] = 1000 + i * 10;
    assert(ttr_calculate_macd(prices, 40, &macd, &signal, &histogram));
    assert(histogram > 0.0);
    puts("ttrade_core: PASS");
    return 0;
}
