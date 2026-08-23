# Android 4.4 LVGL Token View

面向 Hisense Android 4.4.4 / API 19 的横屏额度仪表盘。Java 负责严格 HTTPS、缓存与加密凭据，C/LVGL 负责 `854×480` RGB565 界面、触摸与动画。

## 页面与行为

- 三页横向分页：Overview → Codex → OpenCode Go。
- Overview：Codex Weekly；OpenCode 5H Session、Weekly、Monthly。
- Codex 目前只显示 Weekly；响应中重新出现约 5 小时窗口时会自动切换双额度布局。
- 百分比与进度条均表示已用额度；90% 起变红，100% 显示 `LIMIT REACHED`。
- 60 秒自动刷新，5 分钟后缓存标记为陈旧；两个服务独立失败、独立保留最后成功值。
- 顶部更新时间可点击刷新；支持滑动、卡片直达、底部圆点和详情返回箭头。
- 沉浸式横屏、无状态栏/导航栏，仅前台常亮。

## 固定平台

- Android `minSdk 19` / `targetSdk 28`
- NDK `25.2.9519653`（r25c）
- CMake `3.22.1`
- LVGL `8.3.11`
- ABI `armeabi-v7a`
- RGB565 全帧缓冲 + 80 行 LVGL draw buffer
- Debug native/LVGL 使用 `-O2`，显示与输入周期 16 ms

## 构建与安装

项目需要 JDK 17；系统默认 JDK 较新时先指定：

```powershell
$env:JAVA_HOME = "$env:USERPROFILE\scoop\apps\openjdk17\current"
$env:Path = "$env:JAVA_HOME\bin;$env:Path"
./gradlew.bat assembleDebug
adb install -r app/build/outputs/apk/debug/app-debug.apk
adb shell am start -n com.example.lvglkitkat/com.example.lvglkitkat.TokenViewActivity
```

日志只包含窗口与生命周期信息，不记录 token、API Key、响应正文或认证错误正文：

```powershell
adb logcat -s LVGL-KitKat:I AndroidRuntime:E *:S
```

## 首次配置

`tools/provision.ps1` 面向个人 debug APK：

1. 先验证 `run-as com.example.lvglkitkat` 可用。
2. 发起独立的 Codex device-code OAuth，不复制桌面 Codex refresh token。
3. 从 `OPENCODE_GO_API_KEY` 或安全输入读取 OpenCode Go API Key。
4. 将版本化 JSON 直接经 ADB stdin 写入应用私有目录，不创建电脑端明文临时文件。
5. 应用导入后使用 AndroidKeyStore RSA-2048 包裹随机主密钥，并以 AES-CBC + HMAC-SHA256 encrypt-then-MAC 保存；导入文件会覆写后删除。

```powershell
# 可选；不设置时脚本会安全询问
$env:OPENCODE_GO_API_KEY = "..."
./tools/provision.ps1
Remove-Item Env:OPENCODE_GO_API_KEY -ErrorAction SilentlyContinue
```

多台 ADB 设备时使用 `./tools/provision.ps1 -Serial <serial>`。release APK 可构建，但 v1 配置流程依赖 debug APK 的 `run-as`。

## 数据协议

- Codex：`GET https://chatgpt.com/backend-api/wham/usage`，Bearer access token、`ChatGPT-Account-Id` 与 Codex User-Agent。适配器根据 `limit_window_seconds` 分类窗口，不依赖 primary/secondary 位置。
- OpenCode：`GET https://opencode.ai/zen/go/v1/usage`，Go API Key Bearer token，读取 rolling/weekly/monthly。
- Java 向 native 传固定类型快照；LVGL 不解析供应商 JSON，所有控件只在 native 主循环更新。
- 网络层仍使用 `HttpsURLConnection`，最低 TLS 1.2，内置 KitKat 兼容 Conscrypt，并组合系统信任库与随 APK 固化的 Mozilla CA；主机名严格验证，无忽略证书错误的降级路径。

Codex 用量路由来自官方开源客户端，但不是承诺稳定的公开 REST，因此被隔离在 `CodexQuotaProvider` 中，可单独替换：

- [Codex app-server 文档](https://developers.openai.com/codex/app-server/)
- [Codex 官方客户端 rate-limit 实现](https://github.com/openai/codex/blob/main/codex-rs/backend-client/src/client/rate_limit_resets.rs)
- [OpenCode Go usage 路由](https://github.com/anomalyco/opencode/blob/dev/packages/console/app/src/routes/zen/go/v1/usage.ts)
- [OpenCode Go 限额说明](https://dev.opencode.ai/docs/go/)

## 测试

```powershell
./gradlew.bat testDebugUnitTest
./gradlew.bat connectedDebugAndroidTest
./gradlew.bat assembleDebug assembleRelease
git diff --check
```

本地测试使用脱敏 fixture 覆盖窗口分类、缺失项、rate-limited 和百分比边界。真机测试覆盖 API 19 Keystore 导入/解密/篡改检测，以及严格 TLS 连接。

当前 Hisense 网络上，`auth.openai.com` 与 `opencode.ai` 真机 TLS 测试通过；`chatgpt.com` 的 Cloudflare 边缘会在 ClientHello 后主动 reset，即便 Conscrypt、TLS 1.2/1.3、SNI、ALPN 与两个当前边缘 IP 均已验证。对应测试会明确标记为环境跳过，应用显示缓存/离线状态，不会降低证书安全。若实际 Codex 请求同样被 reset，需要让手机使用可访问该边缘的网络；应用不依赖常驻电脑，也不内置代理。
