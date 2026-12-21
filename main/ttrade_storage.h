#pragma once
#include "ttrade_core.h"
#include "esp_err.h"

/* 保存模拟账户到 NVS；仅写应用命名空间，不清空其它 NVS 数据。 */
esp_err_t ttr_storage_save(const ttr_account_t *account);
/* 加载并校验版本、长度、CRC 和关键计数；不存在记录时返回 ESP_ERR_NOT_FOUND。 */
esp_err_t ttr_storage_load(ttr_account_t *account);
