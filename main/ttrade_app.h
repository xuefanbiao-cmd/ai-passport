#pragma once
#include "esp_err.h"
#include "ttrade_core.h"
#include <stddef.h>
#include <stdint.h>

/* Starts the standalone A-share simulator application. */
esp_err_t ttrade_app_start(void);

esp_err_t ttrade_app_add_base_positions(const char codes[][TTR_CODE_LEN],
                                        const int32_t *shares,
                                        const int64_t *average_cost_fen,
                                        size_t count);

esp_err_t ttrade_app_validate_watchlist(const char *const *codes, size_t count);
