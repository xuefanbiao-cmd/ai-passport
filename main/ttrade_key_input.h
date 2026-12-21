#pragma once

#include "esp_err.h"

/*
 * Start a USB-Serial-JTAG input task that accepts the Financial API key.
 * Input characters are never echoed or logged. The key is held in RAM only;
 * after reboot, enter it again. Keep the serial terminal's local echo disabled.
 */
esp_err_t ttrade_key_input_start(void);
