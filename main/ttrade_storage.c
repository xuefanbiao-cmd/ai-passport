#include "ttrade_storage.h"
#include "nvs.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define TTR_NVS_NAMESPACE "ttrade"
#define TTR_NVS_KEY "account_v1"
#define TTR_STORAGE_MAGIC 0x54545231u
#define TTR_STORAGE_VERSION 1u

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t payload_size;
    ttr_account_t account;
    uint32_t crc32;
} ttr_storage_record_t;

/* CRC-32/ISO-HDLC，保护断电写入及损坏数据；不用于密码学认证。 */
static uint32_t crc32_bytes(const void *data, size_t size)
{
    const uint8_t *bytes = data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

/* 拒绝超出容量、负数或内部持仓关系不一致的记录。 */
static bool account_valid(const ttr_account_t *a)
{
    if (!a || a->cash_fen < 0 || a->holding_count > TTR_MAX_SYMBOLS ||
        a->history_count > TTR_HISTORY_CAPACITY || a->history_next >= TTR_HISTORY_CAPACITY)
        return false;
    for (size_t i = 0; i < a->holding_count; ++i) {
        const ttr_holding_t *h = &a->holdings[i];
        if (h->total_shares < 0 || h->sellable_shares < 0 ||
            h->sellable_shares > h->total_shares || h->bought_today_shares < 0 ||
            h->bought_today_shares > h->total_shares - h->sellable_shares ||
            h->average_cost_fen < 0 ||
            memchr(h->code, '\0', sizeof(h->code)) != h->code + 6) return false;
        for (size_t j = 0; j < 6; ++j)
            if (h->code[j] < '0' || h->code[j] > '9') return false;
    }
    return true;
}

/* NVS 原子提交一份带版本和 CRC 的快照；不清除其它应用数据。 */
esp_err_t ttr_storage_save(const ttr_account_t *account)
{
    if (!account_valid(account)) return ESP_ERR_INVALID_ARG;
    ttr_storage_record_t *record = calloc(1, sizeof(*record));
    if (!record) return ESP_ERR_NO_MEM;
    record->magic = TTR_STORAGE_MAGIC;
    record->version = TTR_STORAGE_VERSION;
    record->payload_size = (uint16_t)sizeof(record->account);
    record->account = *account;
    record->crc32 = crc32_bytes(record, offsetof(ttr_storage_record_t, crc32));

    nvs_handle_t handle;
    esp_err_t err = nvs_open(TTR_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_OK) {
        err = nvs_set_blob(handle, TTR_NVS_KEY, record, sizeof(*record));
        if (err == ESP_OK) err = nvs_commit(handle);
        nvs_close(handle);
    }
    memset(record, 0, sizeof(*record));
    free(record);
    return err;
}

/* 读取快照；版本、长度、CRC 或持仓约束失败时拒绝载入。 */
esp_err_t ttr_storage_load(ttr_account_t *account)
{
    if (!account) return ESP_ERR_INVALID_ARG;
    ttr_storage_record_t *record = calloc(1, sizeof(*record));
    if (!record) return ESP_ERR_NO_MEM;
    size_t size = sizeof(*record);
    nvs_handle_t handle;
    esp_err_t err = nvs_open(TTR_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_OK) {
        err = nvs_get_blob(handle, TTR_NVS_KEY, record, &size);
        nvs_close(handle);
    } else if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_ERR_NOT_FOUND;
    }
    if (err == ESP_ERR_NVS_NOT_FOUND) err = ESP_ERR_NOT_FOUND;
    if (err == ESP_OK) {
        if (size != sizeof(*record) || record->magic != TTR_STORAGE_MAGIC ||
            record->version != TTR_STORAGE_VERSION ||
            record->payload_size != sizeof(record->account) ||
            record->crc32 != crc32_bytes(record, offsetof(ttr_storage_record_t, crc32)) ||
            !account_valid(&record->account)) {
            err = ESP_ERR_INVALID_STATE;
        } else {
            *account = record->account;
        }
    }
    memset(record, 0, sizeof(*record));
    free(record);
    return err;
}
