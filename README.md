# Codex Quota 1.7.1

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
Codex 与 agy 均可在插件设置中独立填写 5–1800 秒或 1–30 分钟。Codex 默认 60 秒，agy 默认 300 秒。插件菜单的“立即刷新额度”会触发两者刷新。
设置保存于 `%APPDATA%/TrafficMonitor/CodexQuota.ini`。显示模式对两个来源生效。

## Antigravity (agy)

1. 在插件选项勾选「启用 agy 网页主动同步（Firefox）」，然后从插件菜单点「登录 agy 后台 Firefox」。
2. 首次设置会打开一个专用 Firefox 窗口。可以先在其中的 Firefox 同步设置登录自己的 Mozilla 账户；已启用密码同步的用户可用 Firefox 自动填写 Google 登录。登录 Antigravity，看到官网主页后，关闭专用窗口。
3. 此后 TrafficMonitor 按 `AgyRefreshSeconds` 定时启动无界面 Firefox，在官网的模型菜单展开 View Usage，读取 Gemini、Claude/GPT 各自的 5h 和周额度。每轮读取完成后，辅助程序和专用浏览器进程退出。可以完全关闭日常 Firefox。可勾选「agy 查询间隔随机波动（±10%）」；默认关闭（`AgyJitter=0`）。每轮完成后独立抽取下一轮等待时间，始终限制在 5 秒至 30 分钟。例如设置 5 分钟时，等待时间为 4 分 30 秒至 5 分 30 秒。「立即刷新额度」可手动触发。
4. 登录失效时显示 `LOGIN`，从同一个插件菜单重新登录即可。`PAGE` 表示额度面板未返回完整数据，`CHECK` 表示浏览器或网络未及时完成查询，`FIREFOX` 表示未找到 Firefox。停用 agy 会取消正在运行的后台查询。重启 TrafficMonitor 后更新显示列表。

专用配置位于 `%LOCALAPPDATA%/TrafficMonitor/AgyWeb/FirefoxProfile`，Google 会话由 Firefox 保存。插件通过 Firefox 的本机 WebDriver BiDi 操作官网界面，快照写入同目录上一级的 `usage.json`。登录窗口使用 Firefox 自己的交互式登录。新版运行只需 DLL、同包的 AgyWebSync.exe 和已安装的 Firefox。1.6.2 的同步页可关闭，旧 Tampermonkey 脚本可停用。

## 诊断日志

插件菜单可打开 `%LOCALAPPDATA%/TrafficMonitor/CodexQuota.log`。
日志记录 Codex 查询阶段、耗时和错误类别。agy 后台查询记录结果码。最近一轮的额度或错误状态可在本地 usage.json 查看。
超过约 1 MiB 轮换为 `.log.1`，最多保留当前文件和一份备份。

## 构建

运行 `build.cmd`。需要 MSVC x86/x64 C++ Build Tools 和 Windows SDK；可用 VSROOT 指定安装位置，默认通过 vswhere 检测；本项目也会优先使用 `.tools/msvc/setup_x86.bat` 和 `setup_x64.bat`，或使用 PORTABLE_MSVC 指定的便携工具链。
脚本构建两种架构并运行额度解析、插件加载和卸载、显示项接口、倒计时、阈值和 GDI 像素测试。自动测试使用模拟 Codex app-server，不访问网络或 Windows 凭据。
原生源码在 src，Firefox 同步源码在 websync。运行 python websync/test_firefox.py 可验证无界面 Firefox 的连续启动、网页会话复用、面板读取和登录失效。历史版本文件夹和 zip 保留为旧交付存档，不进入 Git。
Git 的 v1.0.0–v1.2.1 标签对应按已有源码快照恢复的四批提交；提交时间为本次归档时间。

## 许可

原创代码使用 MIT。TrafficMonitor 接口头文件及 nlohmann/json 保留随包上游许可。
