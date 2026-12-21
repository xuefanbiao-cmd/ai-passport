#pragma once
#include "esp_err.h"
#include "ttrade_core.h"
#include <stddef.h>
#include <stdint.h>

/* Starts the standalone A-share simulator application. */
esp_err_t ttrade_app_start(void);

/* Add a pre-existing simulation holding (shares become immediately sellable). */
esp_err_t ttrade_app_add_base_holding(const char *code, int32_t shares,
                                      int64_t average_cost_fen);

esp_err_t ttrade_app_add_base_positions(const char codes[][TTR_CODE_LEN],
                                        const int32_t *shares,
                                        const int64_t *average_cost_fen,
                                        size_t count);
