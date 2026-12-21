#include "ttrade_watchlist_storage.h"

#include "nvs.h"
#include <stddef.h>
#include <string.h>

#define WATCHLIST_KEY "watchlist_v1"
#define WATCHLIST_MAGIC 0x54545731u
#define WATCHLIST_VERSION 1u

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t count;
    char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN];
    uint32_t crc32;
} watchlist_record_t;

static uint32_t crc32_bytes(const void *data, size_t size)
{
    const uint8_t *bytes = data;
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= bytes[i];
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1u));
    }
    return ~crc;
}

static bool code_valid(const char *code)
{
    if (!code || memchr(code, '\0', TTR_CODE_LEN) != code + 6) return false;
    for (size_t i = 0; i < 6; ++i)
        if (code[i] < '0' || code[i] > '9') return false;
    return code[0] == '6' || code[0] == '0' || code[0] == '2' ||
           code[0] == '3' || code[0] == '4' || code[0] == '8';
}

esp_err_t ttrade_watchlist_save(const char codes[][TTR_CODE_LEN], size_t count)
{
    if ((!codes && count) || count > TTR_MAX_SYMBOLS) return ESP_ERR_INVALID_ARG;
    watchlist_record_t record = { .magic = WATCHLIST_MAGIC,
                                  .version = WATCHLIST_VERSION,
                                  .count = (uint16_t)count };
    for (size_t i = 0; i < count; ++i) {
        if (!code_valid(codes[i])) return ESP_ERR_INVALID_ARG;
        for (size_t j = 0; j < i; ++j)
            if (strcmp(codes[i], codes[j]) == 0) return ESP_ERR_INVALID_ARG;
        memcpy(record.codes[i], codes[i], TTR_CODE_LEN);
    }
    record.crc32 = crc32_bytes(&record, offsetof(watchlist_record_t, crc32));

    nvs_handle_t handle;
    esp_err_t err = nvs_open("ttrade", NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(handle, WATCHLIST_KEY, &record, sizeof(record));
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

esp_err_t ttrade_watchlist_load(char codes[TTR_MAX_SYMBOLS][TTR_CODE_LEN], size_t *count)
{
    if (!codes || !count) return ESP_ERR_INVALID_ARG;
    watchlist_record_t record;
    size_t size = sizeof(record);
    nvs_handle_t handle;
    esp_err_t err = nvs_open("ttrade", NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) return err;
    err = nvs_get_blob(handle, WATCHLIST_KEY, &record, &size);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_ERR_NOT_FOUND;
    if (err != ESP_OK) return err;
    if (size != sizeof(record) || record.magic != WATCHLIST_MAGIC ||
        record.version != WATCHLIST_VERSION || record.count > TTR_MAX_SYMBOLS ||
        record.crc32 != crc32_bytes(&record, offsetof(watchlist_record_t, crc32)))
        return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < record.count; ++i) {
        if (!code_valid(record.codes[i])) return ESP_ERR_INVALID_STATE;
        for (size_t j = 0; j < i; ++j)
            if (strcmp(record.codes[i], record.codes[j]) == 0) return ESP_ERR_INVALID_STATE;
    }
    memcpy(codes, record.codes, sizeof(record.codes));
    *count = record.count;
    return ESP_OK;
}
