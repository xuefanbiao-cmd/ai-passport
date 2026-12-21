#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

/* Ensure system time is valid for TLS certificate verification and trade dates. */
bool ttr_time_is_valid(void);
esp_err_t ttr_time_ensure_synced(uint32_t timeout_ms);
