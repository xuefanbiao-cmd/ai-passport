#pragma once

#include "esp_err.h"
#include "ttrade_core.h"
#include <stddef.h>

esp_err_t ttrade_watchlist_save(const char codes[][TTR_CODE_LEN], size_t count);
esp_err_t ttrade_watchlist_load(char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN], size_t *count);
