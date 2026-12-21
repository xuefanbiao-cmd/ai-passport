<p align="right">
  <strong>English</strong> · <a href="ttrade-runtime.zh_CN.md">简体中文</a>
</p>

# A-share T-trading application runtime

## Scope

This branch now contains a standalone simulator application assembled from the trading core, Tonghuashun snapshot client, BLUFI Wi-Fi provisioning, a background market poller, local setup input, and a compact LVGL screen.

It is a simulation-only application. It does not connect to a broker, create orders, or execute live trades.

## First-time setup

1. Connect the device to a computer with a USB data cable and open the USB Serial/JTAG console (115200 baud).
2. Disable local terminal echo before entering credentials. The firmware reads the Financial API key without echoing or logging the characters.
3. At the `[THS]` prompt, paste the API key obtained from the [official Financial API console](https://fuyao.aicubes.cn/admin/) and press Enter.
4. Enter up to 10 six-digit A-share codes separated by commas, for example `600519,000001,300750`. Press Enter to keep an existing saved watchlist.
5. Optionally enter initial base positions in the format `code:shares:averageCostYuan`, separated by semicolons, for example `600519:100:1500.00;000001:200:12.34`. Each base-position code must also be in the watchlist. Press Enter to skip.
6. On the phone, open the mini program **蓝牙配网-FoloToy AI PASSPORT**, connect to the device advertised as `BLUFI_FoloPassport`, and provide a 2.4 GHz Wi-Fi network. Wait until the device reports Wi-Fi connected.

The setup task does not print the API key. The initial prompt validates only local length; the server authenticates it on the first API request. If the server rejects it, reboot and enter the correct key again. Do not paste the key into chat, source files, screenshots, or issue reports.

## Credential persistence and security

- The Financial API key is held in RAM only. It is not written to NVS or logs. Enter it again after every reboot.
- Wi-Fi credentials use `WIFI_STORAGE_RAM` and are not persisted to flash. Re-provision Wi-Fi after every reboot.
- The watchlist and simulation account are stored in the existing NVS namespace with version/CRC checks. They are not secrets.
- The baseline partition table does not enable NVS encryption or flash encryption. This branch deliberately does not enable irreversible eFuse security settings or store API/Wi-Fi secrets in plaintext NVS.

## Screen and controls

The screen uses English text and the configured Montserrat fonts; it does not claim general Chinese glyph support.

- Watchlist: UP/DOWN selects a symbol; OK opens the simulation trade screen.
- Trade screen: UP/DOWN changes quantity in 100-share steps; OK switches BUY/SELL; hold OK confirms a simulated trade; hold UP returns to the watchlist.
- The initial simulated cash balance is CNY 100,000.00 when no saved account exists.
- Initial base positions supplied during setup are treated as already sellable.
- The watchlist editor refuses to remove any symbol that still has a simulated position; sell or close the position before removing it.
- Same-day simulated buys are not sellable on the same day. They become sellable when a later calendar-confirmed trading date is rolled into the account.
- A trade is blocked when the selected quote is missing, its upstream timestamp is more than 90 seconds behind SNTP time, the official calendar is unavailable, or the device is outside a verified continuous trading session.
- A successful trade is committed to NVS. If persistence fails, the in-memory account is rolled back.

## Market-data behavior

- The app batches up to 10 symbols into one Tonghuashun snapshot request.
- After Wi-Fi connects, the market worker synchronizes system time through SNTP before HTTPS so certificate validity can be checked. If time synchronization fails, market requests remain paused and retry later.
- The worker fetches the official rolling A-share trading calendar once per local date. Simulated trades are allowed only on a calendar-confirmed trading day and during the continuous sessions 09:30–11:30 and 13:00–14:57 Asia/Shanghai. Missing or stale calendar data blocks trades.
- The default snapshot poll interval is 60 seconds; HTTP timeout is 8 seconds. Repeated errors use bounded backoff up to 300 seconds.
- The snapshot `data.timestamp` is the batch-level upstream data-ready time and may be `null` when no valid upstream data exists. The app requires a non-null source timestamp and marks it stale when it is more than 90 seconds behind SNTP system time; local receipt time is tracked separately. It also blocks trades when the selected symbol has zero cumulative volume/turnover. The API timestamp is not a per-symbol tick timestamp, so stale data for an illiquid symbol cannot be ruled out completely.
- The displayed VWAP is calculated as cumulative snapshot turnover divided by cumulative volume.
- The app fetches forward-adjusted daily bars (1d) one symbol per poll cycle, up to 60 latest bars per symbol. Initial indicators may populate gradually across the watchlist.
- RSI(14) and MACD(12,26,9) are calculated from completed daily bars; the current local-date candle is excluded for the whole day and becomes part of the indicator series on the next local date. The UI labels them `D-RSI` and `D-MACD(H)` so they cannot be mistaken for intraday signals.
- The public Financial API does not supply minute bars, tick data, or Level-2 through this REST path. Intraday MACD/RSI and minute-level T signals therefore remain unavailable.

## Current limitations

- The API key and Wi-Fi password must be re-entered after every reboot.
- Watchlist editing and optional base-position import currently use the USB Serial/JTAG setup prompt, not an on-screen keyboard.
- The UI shows the selected quote and account cash/position summary; it is not yet a full charting workstation or a detailed trade-history browser.
- Refresh cadence and data availability remain subject to the user's actual Tonghuashun API entitlement and quota.
- BLUFI is retained for compatibility with the existing FoloToy provisioning mini program. Espressif now describes BLUFI as maintenance-mode and recommends `network_provisioning` for new integrations; migration should wait until the companion app compatibility path is confirmed.

## Validation status

The current development environment does not have ESP-IDF 5.5.3. Firmware build, host tests, and device tests must be reported as **NOT RUN** until they are executed in a compatible environment. BLUFI interoperability, TLS connectivity, API response compatibility, UI layout, heap/stack margins, and actual T+1 behavior still require device verification.
