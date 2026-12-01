# Codex Quota 1.5.5

TrafficMonitor 原生插件，显示已登录的 Codex 和 Antigravity (agy) 账号的真实额度。Codex 额度仍通过本地 app-server 读取。

## 安装

退出 TrafficMonitor，将对应架构的 `bin/x86/CodexQuota.dll` 或 `bin/x64/CodexQuota.dll` 复制到 TrafficMonitor 的 plugins 文件夹，再启动。
本机 TrafficMonitor 1.86 是 32 位，使用 x86 DLL。插件运行不需要 Visual Studio 或额外 C++ 运行库。
Codex 查询需要可运行且已使用 ChatGPT 账号登录的原生 codex.exe。插件可以自动检测，也可以在选项中指定路径。

## 显示和设置

在 TrafficMonitor 的显示项列表中，可分别勾选 `agy Gemini`、`agy Claude/GPT` 和 `agy 使用较多`，也可以同时显示多组。前两组固定显示各自的额度，第三组按 5h 和周窗口分别选择使用更多的一组。已有的 agy 显示项保留原 ID，升级后继续自动选择。
每组均提供 5h额度、周额度、5h刷新时间、周额度刷新时间、5h两行块和周额度两行块。三个 agy 视图共用同一次查询。Codex 另有六个显示项。
TrafficMonitor 1.86 显示两个块时使用“水平排列”。
额度显示整数，例如 `week: 76%`。单行刷新时间项只显示倒计时。5h 倒计时显示小时和分钟，例如 `3h 25m` 或 `0h 07m`。周倒计时显示天数和小时，例如 `1d 21h`。两行块的第二行和悬浮提示使用相同的倒计时格式。悬浮提示依次显示 Codex、agy Gemini 和 agy Claude/GPT 的 5h 与周额度。停用 agy 时会省略其四行结果。
设置支持显示剩余量或使用量。告警始终根据服务器实际使用量判断。

Gemini 和 Claude/GPT 的 `5h` 和 `week` 都为蓝色，冒号、数字和倒计时为白色。正常状态下，Gemini 的百分号为白色，Claude/GPT 的百分号为橙色。“使用较多”项跟随当前分组配色。
实际使用量超过 80% 为黄底，超过 90% 为红底，两种告警的数字与百分号均为白色。两组的窗口名在黄底使用深蓝，在红底使用浅蓝。Codex 正常数值使用主题色。

阈值使用未取整的数值，因此实际 90.1% 会显示整数 90% 并呈红底。失效、缺失或已到重置时刻的数据不触发告警。
Codex 查询间隔可选 5–1800 秒或 1–30 分钟，默认 60 秒。agy 通过 `AgyRefreshSeconds` 单独设置，默认 300 秒，范围为 120–1800 秒。插件菜单的“立即刷新额度”会触发两者刷新。
设置保存于 `%APPDATA%/TrafficMonitor/CodexQuota.ini`。显示模式对两个来源生效。

## Antigravity (agy)

个人订阅用户请注意：此功能读取本机 Antigravity OAuth 令牌并直接调用内部额度接口。Google 开发者论坛对这种只读查询的答复指出，它可能导致 Antigravity 或 Gemini CLI 服务被停用。可在插件选项中取消“启用 Antigravity (agy) 额度查询”，并在官方客户端查看额度。[Antigravity 条款第 6 条](https://antigravity.google/terms) · [只读额度查询问答](https://discuss.ai.google.dev/t/203779/2)

在 agy 中完成登录后，插件会在每次查询时从当前用户的 Windows 凭据管理器读取 `gemini:antigravity`。访问令牌过期时，插件调用已安装的 agy models，再读取当前会话。刷新登录时会读取 Windows 系统代理，为 agy 子进程设置 HTTPS_PROXY，并对需要直连的登录或模型主机设置 NO_PROXY。没有系统代理规则时继承启动环境。如果 PAC 为两个主机指定不同的代理地址，CLI 的单个 HTTPS_PROXY 优先采用登录主机的代理。插件启动 agy 时在子进程中设置 `AGY_CLI_DISABLE_AUTO_UPDATE=true`，避免后台更新检查弹出终端窗口。手动启动 agy 时沿用用户的更新设置。未找到登录时显示 `N/A`。

agy 配额请求使用 `daily-cloudcode-pa.googleapis.com`。插件加载后首次查询时通过 `loadCodeAssist` 获取项目 ID，缺省为 `aicode-consumers`。使用 agy CLI 格式的 User-Agent 查询分组和模型配额。Gemini 周额度取自普通 Gemini 周窗口，独立的 Argon 周窗口单独过滤。“使用较多”项分别比较两个分组的 5h 和周额度，显示相应窗口剩余量更低的分组。剩余量相同时优先显示 Gemini。Gemini 周额度在服务器未返回该窗口时显示 `N/A`。

插件首次查询时通过 `agy --version` 获取已安装版本并缓存 User-Agent，读取失败时使用 1.5.20。agy HTTPS 请求使用 WinHTTP，按目标 URL 查询当前用户的系统代理设置。优先尝试自动配置脚本或自动检测，失败时使用系统手动代理及其绕过规则。未设置系统代理时按顺序尝试 `HTTPS_PROXY`、`HTTP_PROXY`、`ALL_PROXY`，均未设置时直连。额度查询由插件发起。

“启用 Antigravity (agy) 额度查询”默认关闭（`AgyEnabled=0`），已有配置保留保存的开关值。保存后立即开始或停止 agy 轮询。完全退出并重新启动 TrafficMonitor 后，“显示设置”才会更新：关闭时插件仅列出 6 个 Codex 项，开启时另列出 18 个 agy 项。

## 诊断日志

插件菜单可打开 `%LOCALAPPDATA%/TrafficMonitor/CodexQuota.log`。
日志记录查询阶段、耗时和错误类别。agy 日志另含 HTTP 状态和代理来源类别。日志不记录令牌、账号标识、原始响应或代理地址。
超过约 1 MiB 轮换为 `.log.1`，最多保留当前文件和一份备份。

## 构建

运行 `build.cmd`。需要 MSVC x86/x64 C++ Build Tools 和 Windows SDK；可用 VSROOT 指定安装位置，默认通过 vswhere 检测；本项目也会优先使用 `.tools/msvc/setup_x86.bat` 和 `setup_x64.bat`，或使用 PORTABLE_MSVC 指定的便携工具链。
脚本构建两种架构并运行额度解析、插件加载和卸载、十二项接口、倒计时、阈值和 GDI 像素测试。自动测试使用模拟 Codex app-server，不访问网络或 Windows 凭据。
源码位于项目根目录 src；历史版本文件夹和 zip 保留为旧交付存档，不进入 Git。
Git 的 v1.0.0–v1.2.1 标签对应按已有源码快照恢复的四批提交；提交时间为本次归档时间。

## 许可

原创代码使用 MIT。TrafficMonitor 接口头文件及 nlohmann/json 保留随包上游许可。
