# Codex Quota 1.6.2

TrafficMonitor 原生插件，显示已登录的 Codex 和 Antigravity (agy) 账号的真实额度。Codex 额度仍通过本地 app-server 读取。

## 安装

退出 TrafficMonitor，将对应架构的 `bin/x86/CodexQuota.dll` 或 `bin/x64/CodexQuota.dll` 复制到 TrafficMonitor 的 plugins 文件夹。使用 agy 时，再把同一架构目录里的 AgyWebSync.exe 放在 DLL 旁边，然后启动 TrafficMonitor。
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

1. 在插件选项勾选「启用 agy 网页主动同步（Firefox）」。在插件菜单点「打开 agy 网页同步（Firefox）」。它会使用 Firefox 的日常配置新建一个独立窗口。
2. 首次在同步页点「安装同步脚本」，在 Tampermonkey 中确认，然后返回同步页刷新。需要登录时用「打开官网或登录」选择 Google 账号。已有的第一个 Google 会话（官网路径 `/u/0/remote`）可以直接使用。
3. 保留独立窗口，让同步页保持为该窗口当前选中的标签页。每到查询时间，当前页进入官网的模型选择菜单和 View Usage，读取 Gemini 与 Claude/GPT 各自的 5h 和周额度，再自动返回同步页。可以继续使用其他窗口。当 Firefox 将同步页标记为隐藏（例如切换标签或最小化窗口）时，新查询等待页面恢复可见。普通官网标签页可关闭。浏览器退出或同步页关闭后，可用插件菜单重新打开。
4. `TAB` 表示等待同步页连接。`LOGIN` 表示需要登录。`PAGE` 表示未读到完整面板。`CHECK` 表示后台页未及时返回。登录或修复页面问题后，可在同步页点「立即重试」。

agy 同步默认关闭，默认间隔 5 分钟。设置在 `AgyEnabled` 和 `AgyRefreshSeconds` 中。开关立即控制查询，重启 TrafficMonitor 后更新显示列表。开启后可选 18 个 agy 项，关闭后仅列出 6 个 Codex 项。

Google 登录和联网由 Firefox 与官网处理。同步脚本只在同步任务打开的官网页操作模型菜单。同步服务绑定本机 `127.0.0.1:39267`，读取结果保存到 `%LOCALAPPDATA%/TrafficMonitor/AgyWeb/usage.json`。其中的百分比来自页面，倒计时按官网显示精度换算，页面省略重置时间时显示 N/A。同步服务在停用 agy 或 TrafficMonitor 退出时结束。

## 诊断日志

插件菜单可打开 `%LOCALAPPDATA%/TrafficMonitor/CodexQuota.log`。
日志记录 Codex 查询阶段、耗时和错误类别。agy 网页同步状态可在同步页和本地 usage.json 查看。
超过约 1 MiB 轮换为 `.log.1`，最多保留当前文件和一份备份。

## 构建

运行 `build.cmd`。需要 MSVC x86/x64 C++ Build Tools 和 Windows SDK；可用 VSROOT 指定安装位置，默认通过 vswhere 检测；本项目也会优先使用 `.tools/msvc/setup_x86.bat` 和 `setup_x64.bat`，或使用 PORTABLE_MSVC 指定的便携工具链。
脚本构建两种架构并运行额度解析、插件加载和卸载、显示项接口、倒计时、阈值和 GDI 像素测试。自动测试使用模拟 Codex app-server，不访问网络或 Windows 凭据。
原生源码在 src，Firefox 同步源码在 websync。运行 python websync/test_firefox.py 可测试本地模拟页面与同步服务的完整数据传递。历史版本文件夹和 zip 保留为旧交付存档，不进入 Git。
Git 的 v1.0.0–v1.2.1 标签对应按已有源码快照恢复的四批提交；提交时间为本次归档时间。

## 许可

原创代码使用 MIT。TrafficMonitor 接口头文件及 nlohmann/json 保留随包上游许可。
