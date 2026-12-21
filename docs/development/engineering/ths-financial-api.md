<p align="right">
  <strong>English</strong> · <a href="ths-financial-api.zh_CN.md">简体中文</a>
</p>

# Tonghuashun Financial API Integration

## Data source and scope

The application uses Tonghuashun's official Financial API over HTTPS REST:

- Base URL: `https://fuyao.aicubes.cn`
- Snapshot: `GET /api/a-share/prices/snapshot`
- Authentication: HTTP header `X-api-key`
- Success requires HTTP 200 and JSON response `code == 0`.
- A snapshot request accepts up to 10 complete `thscode` values, such as `600519.SH`.

The public API exposes live snapshots and historical daily bars; public REST does not expose minute bars, tick, or Level-2. Therefore the current VWAP can only be estimated from cumulative daily turnover / volume in the snapshot, while MACD/RSI use historical daily bars. Do not label daily indicators as intraday indicators. Account entitlements, quotas, and data coverage depend on the user's actual Tonghuashun account.

References: [official API overview](https://github.com/Hithink-Tech-Org/Financial-API/blob/main/skills/hithink-finance/references/api.md), [A-share price API contract](https://github.com/Hithink-Tech-Org/Financial-API/blob/main/docs/api/a-share/prices.md).

## Firmware module

- `main/ttrade_ths_api.h` / `.c`: runtime API key, batched HTTPS snapshot request, response-size limit, JSON envelope/field validation, and CNY yuan-to-fen conversion.
- Uses ESP-IDF `esp_http_client` and the built-in certificate bundle for TLS verification; certificate validation must never be disabled.
- Requests perform blocking I/O and must run in a worker task, never in LVGL or button callbacks.
- Network errors, non-200 HTTP status, non-zero API codes, oversized responses, and empty valid results return errors. Never substitute simulated quotes for unavailable real data.

## API key security boundary

The current baseline partition does not enable NVS/Flash Encryption. To avoid persisting the key as plaintext in NVS, this module keeps it only in runtime RAM; the upper layer must provide it again after reboot. Never commit the key or place it in logs, URLs, screenshots, or diagnostic bundles.

Obtain a key from the [Tonghuashun Financial API console](https://fuyao.aicubes.cn/admin/). Do not send the key in chat. Any future persistent storage requires a designed and verified device-side secret-storage solution, including NVS/Flash Encryption enablement, key lifecycle, and recovery. Do not simply write the string into the existing NVS partition.

## Remaining application work

This module alone is not a complete market-data UI. The application still needs to:

1. Implement the redesigned AI T-trading UI and watchlist management.
2. Obtain Wi-Fi connectivity through BLE provisioning or another user-approved method; the current repository Wi-Fi demo only scans APs and does not connect to the internet.
3. Implement local API-key entry/configuration and call `ttr_ths_api_set_key()`.
4. Run snapshot requests in a worker task, choose a refresh interval within account quotas, and handle stale timestamps, bounded backoff, and disconnection state.
5. Connect quotes to the simulated account, indicators, and NVS account persistence.

## Validation status

The current development environment does not have ESP-IDF 5.5.3 and cannot clone GitHub locally. Firmware builds and host tests have therefore not been run. Writing source files to the branch is not evidence of compilation or device validation.
