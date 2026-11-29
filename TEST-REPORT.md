# 1.5.3 验证记录

x86 和 x64 均通过构建、插件加载及代理环境块回归测试。另在清空 HTTP_PROXY、HTTPS_PROXY、ALL_PROXY 和 NO_PROXY 的本机进程中调用插件使用的登录刷新函数，实际安装的 agy models 成功退出，日志确认使用系统代理。用新编译的 x86 DLL 独立查询，Gemini 和 Claude/GPT 的 5h 与周额度均返回有效值。

# 1.5.2 验证记录

像素测试对 Gemini 和 Claude/GPT 两组分别检查蓝色窗口名、白色冒号、百分号和倒计时，覆盖 5h 和 week 的单行、双行与告警状态。

# 1.5.1 验证记录

渲染测试独立检查 Gemini 窗口名和冒号、Claude/GPT 百分号、数字和重置倒计时。覆盖普通、黄色和红色告警，5h 与周额度，以及单行和双行显示。

# 1.5.0 构建验证

Windows 上使用 MSVC 编译 x86 和 x64。两个架构均通过本版本 build.cmd 的插件接口和绘图测试。发布文件的哈希见 SHA256SUMS.txt。
