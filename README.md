# Codex Quota 1.8.0

TrafficMonitor 原生插件，显示已登录的 Codex 和 Antigravity (agy) 账号的真实额度。Codex 额度仍通过本地 app-server 读取。

## 安装

退出 TrafficMonitor，将对应架构的 `bin/x86/CodexQuota.dll` 或 `bin/x64/CodexQuota.dll` 复制到 TrafficMonitor 的 plugins 文件夹。启动 TrafficMonitor。旧版的 AgyWebSync.exe 可从 plugins 目录移除。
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
Codex 与 agy 均可在插件设置中独立填写 5–1800 秒或 1–30 分钟。Codex 默认 60 秒，agy 默认 300 秒。插件菜单的“立即刷新额度”会触发两者刷新。
设置保存于 `%APPDATA%/TrafficMonitor/CodexQuota.ini`。显示模式对两个来源生效。

## Antigravity (agy)

1. 安装官方 Antigravity CLI，在终端运行 `agy` 完成登录。本版实测 CLI 1.5.21。插件优先查找 `%LOCALAPPDATA%/agy/bin/agy.exe`，其次在 PATH 中查找。
2. 在插件设置中勾选「启用 agy CLI 额度查询」，重启 TrafficMonitor 后选择需要的显示项。
3. 每轮在后台运行一次 `agy -p /usage --output-format json`。插件从内置 usage 命令的结构化结果读取两组额度的剩余比例和 UTC 重置时刻。百分比按 CLI 的整数精度显示。缺少窗口显示 `N/A`，没有重置时刻显示 `—`。
4. 可单独设置 agy 查询间隔，或启用 ±10% 随机波动。手动刷新立即触发空闲查询，停用 agy 会取消正在运行的查询。

登录和令牌刷新由官方 CLI 管理。插件支持 Windows 系统代理，仅读取 CLI 的标准输出到内存。旧版专用 Firefox 窗口可以关闭。升级时不会迁移浏览器会话，已有 CLI 登录即可使用。

若显示 `CLI`，请确认已安装 agy。若显示 `ERR`、`TIME` 或 `DATA`，可在终端运行上述命令检查登录、连接或 CLI 版本。`DATA` 表示没有收到可用的结构化额度结果。

## 诊断日志

插件菜单可打开 `%LOCALAPPDATA%/TrafficMonitor/CodexQuota.log`。
日志记录 Codex 查询阶段、耗时和错误类别。agy 查询只记录状态类别和耗时。插件不会把 CLI 的原始输出、账号标识、代理地址或凭据写入日志。
超过约 1 MiB 轮换为 `.log.1`，最多保留当前文件和一份备份。

## 构建

运行 `build.cmd`。需要 MSVC x86/x64 C++ Build Tools 和 Windows SDK；可用 VSROOT 指定安装位置，默认通过 vswhere 检测；本项目也会优先使用 `.tools/msvc/setup_x86.bat` 和 `setup_x64.bat`，或使用 PORTABLE_MSVC 指定的便携工具链。
脚本构建两种架构并运行额度解析、插件加载和卸载、显示项接口、倒计时、阈值和 GDI 像素测试。自动测试用本地程序模拟两种 CLI，覆盖两组额度、缺失窗口、满额重置占位和日志脱敏。
原生源码在 src。发行包包含源码、两种架构的 DLL 和 SHA-256 校验文件。

Git 的 v1.0.0–v1.2.1 标签对应按已有源码快照恢复的四批提交；提交时间为本次归档时间。

## 许可

原创代码使用 MIT。TrafficMonitor 接口头文件及 nlohmann/json 保留随包上游许可。
