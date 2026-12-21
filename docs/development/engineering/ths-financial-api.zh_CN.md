<p align="right">
  <strong>简体中文</strong> · <a href="ths-financial-api.md">English</a>
</p>

# 同花顺金融数据 API 接入说明

## 数据源与范围

应用使用同花顺官方 Financial API 的 HTTPS REST 接口：

- Base URL：`https://fuyao.aicubes.cn`
- 快照：`GET /api/a-share/prices/snapshot`
- 认证：HTTP Header `X-api-key`
- 成功条件：HTTP 200 且 JSON 响应 `code == 0`
- 一次快照最多传入 10 个完整 `thscode`，例如 `600519.SH`。

官方公开接口提供实时快照和历史日 K；公开 REST 不提供分钟 K、tick 或 Level-2。因而当前 VWAP 只能根据快照中的当日累计成交额 / 成交量估算，MACD/RSI 使用历史日线；不得将日线指标标成分钟指标。账户授权、调用额度和数据时间范围以同花顺账号实际权限为准。

参考：[官方 API 总览](https://github.com/Hithink-Tech-Org/Financial-API/blob/main/skills/hithink-finance/references/api.md)、[A 股行情字段契约](https://github.com/Hithink-Tech-Org/Financial-API/blob/main/docs/api/a-share/prices.md)。

## 固件模块

- `main/ttrade_ths_api.h` / `.c`：运行时 API Key、批量快照 HTTPS 请求、响应大小上限、JSON 信封和字段校验、人民币元到分的换算。
- 使用 ESP-IDF `esp_http_client` 和内置证书 bundle 验证 TLS；禁止关闭证书校验。
- 请求为阻塞 I/O，必须由工作任务调用，不可从 LVGL 或按键回调调用。
- 网络错误、HTTP 非 200、业务 code 非 0、响应过大或没有有效记录均返回错误；不得以模拟行情替代真实数据。

## API Key 安全边界

当前基线分区没有启用 NVS/Flash Encryption。为避免把密钥以明文写入 NVS，本模块只将 API Key 保存在运行时 RAM 中；重启后需由上层安全配置流程重新提供。不得将 Key 提交到 Git、写入日志、URL、截图或诊断包。

获取 Key：打开 [同花顺 Financial API 管理页](https://fuyao.aicubes.cn/admin/)。不要把 Key 发到聊天中。未来若要持久化，必须先设计并验证设备端安全存储方案（包括 NVS/Flash Encryption 的启用、密钥生命周期与恢复流程），不能简单把字符串写入现有 NVS。

## 尚未完成的应用层工作

本次模块不等于完整行情 UI。应用还需要：
1. 完成独立的 AI 做 T 应用 UI 和自选股维护界面。
2. 从蓝牙配网或其他用户确认的方式取得 Wi-Fi 连接；当前仓库的 Wi-Fi demo 只扫描 AP，不会连接互联网。
3. 设计本地 API Key 输入/配置流程，调用 `ttr_ths_api_set_key()`。
4. 将快照请求放入工作任务，按账号限额设置刷新间隔，处理过期时间戳、重试退避和断线状态。
5. 连接模拟账户状态、指标展示和 NVS 账户持久化。

## 验证状态

当前开发环境没有 ESP-IDF 5.5.3，且无法从本地访问 GitHub 克隆仓库，因此尚未运行固件构建或 host tests。不要把代码已写入分支描述为编译通过或设备已验证。
