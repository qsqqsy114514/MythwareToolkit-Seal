# MythwareToolkit · V1.3.2 海豹魔改版（Seal）

> **本仓库为极域工具包 V1.3.2 的海豹魔改版**：在原版（**小流汗黄豆 & Jsenn123**）基础上内置 7 个 32 位 DLL 注入模块，并重写了广播窗口控制（v2，不再依赖极域自带的 1004 按钮）、自动退出黑屏（黑屏窗口化 + 进程内保护）与运行时 UIAccess 置顶。
>
> 版本号沿用上游 `1.3.2`，后缀 `Seal`；详见 [海豹魔改版说明](海豹魔改版说明.md) 与 [使用说明](使用说明.txt)。

**上游主仓库**：[BengbuGuards/MythwareToolkit](https://github.com/BengbuGuards/MythwareToolkit)（原版 v1.3.2，原版作者 小流汗黄豆 & Jsenn123）　·　**本仓库**：海豹魔改版（Seal）

**当前版本**：v1.3.2 海豹魔改版（`1.3.2-Seal`）　·　**产物**：`bin/MythwareToolkit.v1.3.2-Seal.x86.exe`（32 位，免安装 / 免签名 / 免证书）

**[更新日志](CHANGELOG.md)** | **[开发者文档](DEV.md)** | **[海豹魔改版说明](海豹魔改版说明.md)**

> 有问题请加 Q 群：828869154

极域工具包，支持极域以及学生机房管理助手的工具。

---

## 界面展示

![主界面](docs/mainwindow.png)

*主界面（V1.3.2 海豹魔改版，528×330 原生窗口）*

---

## 目录

- [亮点与最新改动](#亮点与最新改动)
- [功能](#功能)
- [内置 DLL 注入面板](#内置-dll-注入面板)
- [广播窗口控制（BroadcastCtrl.dll v2）](#广播窗口控制broadcastctrldll-v2)
- [隐藏窗口 / 反截屏（HideCapture.dll）](#隐藏窗口--反截屏hidecapturedll)
- [进程创建拦截与审批（BlockCreateProc.dll / ProcAlert.dll）](#进程创建拦截与审批blockcreateprocdll--procalertdll)
- [输入相关（UnlockInput.dll / InputGuard.dll）](#输入相关unlockinputdll--inputguarddll)
- [禁止结束进程（BlockKill.dll）](#禁止结束进程blockkilldll)
- [自动退出黑屏（黑屏窗口化 + BlackGuard）](#自动退出黑屏黑屏窗口化--blackguard)
- [Z 序置顶：运行时 UIAccess](#z-序置顶运行时-uiaccess)
- [使用教程](#使用教程)
- [构建](#构建)
- [目录结构](#目录结构)
- [附录](#附录)
- [与上游主仓库的关系](#与上游主仓库的关系)
- [致谢与署名](#致谢与署名)

---

## 亮点与最新改动

### 2026-12-31 · BroadcastCtrl.dll v2 重写

- **彻底不依赖 1004 控件**：不再模拟点击极域广播窗口自带的 1004「全屏 / 还原」按钮，也不发 `WM_COMMAND 1004`；窗口化 / 全屏化全部由 DLL 自己改样式 + `SetWindowPos` 完成。
- **内容跟着窗口走**：接管时采集所有后代窗口的归一化布局，主内容子窗口按 16:9 等比居中适配，其余控件保持原像素按比例定位；全屏 ↔ 窗口化、拖动缩放都会重排，不再出现画面显示不全。
- **防回弹**：窗口化状态下用 MinHook 拦截应用把广播窗口拉回全屏 / 置顶、把内容子窗口拉回全屏尺寸的调用，并改写为归一化后的期望矩形。
- **Esc 切换**：独立线程安装 `WH_KEYBOARD_LL` 低级键盘钩子（自带消息循环），焦点在广播窗口或其任意子控件上即可在「窗口化非置顶 ↔ 全屏置顶」间切换并吞掉按键。
- **统一切换入口**：注册消息 `BroadcastCtrl.Toggle`（`1=窗口化 / 2=全屏 / 0=未接管`）。工具包按钮与悬浮窗中键都走这条消息（工具包自身不再改广播窗口样式、也不再碰 1004——原版内置控制已停用）；DLL 未注入时只提示先勾选「广播窗口控制」。
- **卸载修复**：Esc 被低级键盘钩子吞掉后，user32 会 pin 住钩子模块，仅靠 `FreeLibrary` 可能不会执行 `DllMain(PROCESS_DETACH)`。新增注册消息 `BroadcastCtrl.Unload`（在目标窗口 UI 线程内停线程、摘钩子、还原窗口与子类化，返回 `0x1234`），工具包 `UnloadDllNow` 在 `FreeLibrary` 前先发这条消息，卸载后窗口完整恢复极域原样。

### 此前改动（v1.3.2-Seal）

- **内置 7 个 32 位 DLL 注入模块**（默认全开，仅注入学生端 `StudentMain.exe`，极域重启后自动补注入，勾选/取消即注入/卸载）：
  - `BroadcastCtrl.dll` —— 广播窗口控制 + 黑屏窗口进程内保护（详见下文 v2 重写）
  - `HideCapture.dll` —— **隐藏窗口 / 反截屏**：让极域截屏只能截到桌面（壁纸 + 桌面图标 + 任务栏），不是黑屏也不是让截屏失败（详见下文）
  - `ProcAlert.dll` —— 极域创建进程前弹置顶审批框（来源 API / 程序 / 命令行 / 工作目录 / PID），带洪泛熔断
  - `BlockCreateProc.dll` —— 直接禁止极域创建任何新进程
  - `UnlockInput.dll` —— 进程内解除极域输入锁（`BlockInput` / `ClipCursor` / 禁装钩子）
  - `InputGuard.dll` —— 丢弃教师端 `SendInput` / `mouse_event` / `keybd_event` 合成输入（原 AntiMonitor 拆分，去掉取屏拦截）
  - `BlockKill.dll` —— 防杀：拦截 `TerminateProcess` 与带 `PROCESS_TERMINATE` 的 `OpenProcess`
- **自动退出黑屏**：黑屏窗口改成可拖动 / 缩放 / 最小化的普通窗口（非全屏、非置顶），内容随窗口等比缩放，Esc 在窗口化与全屏置顶间切换，进程内 BlackGuard 拦截应用反复拉回全屏，工具包 40ms 兜底。
- **运行时 UIAccess 令牌置顶**：去掉 `uiAccess=true` 清单、自签名与 `Program Files` 部署，exe 放任意位置直接运行，Win8+ 自动进入 `ZBID_UIACCESS` 最高 Z 序分层。

---

## 功能

### 主界面

| 极域控制 | 高级工具 | 功能开关 |
|----------|----------|----------|
| 杀学生机房管理助手 | 一键解禁系统程序 | 置顶此窗口 |
| 杀掉/恢复极域 | 重启资源管理器 | 解鼠标锁 |
| 广播窗口化 | 解除极域网络限制 | 解键盘锁 |
| 动态密码计算器 | 解除极域U盘限制 | 防止截屏 |
| | MeltdownDFC / crdisk | 启用鼠标检测弹窗 |
| | 退出黑屏 / 显隐悬浮窗 | |

### 悬浮窗

| 操作 | 功能 |
|------|------|
| 左键 | 显示/隐藏主界面 |
| 中键 | 广播窗口化/全屏化切换 |
| 右键菜单 | 打开面板 · 退出黑屏 · 最小化焦点窗口 · 杀掉极域 · 杀机房助手 · 解禁系统程序 · 退出 |

### 安全保护

- **防杀进程**：启动即开启，任务管理器无法结束（可能会偶遇界面应用主界面会被闪杀，目前还未排查到原因）
- **全面防截屏**：主界面、悬浮窗、弹窗、右键菜单均对教师端监控不可见（窗口级 `WDA_EXCLUDEFROMCAPTURE`）；而让极域截屏只能截到桌面（台上窗口全部隐身）由注入的 [`HideCapture.dll`](#隐藏窗口--反截屏hidecapturedll) 负责
- **进程创建可控**：可对极域的每一次创建进程弹窗审批（`ProcAlert.dll`）或一律拒绝（`BlockCreateProc.dll`）
- **输入保护**：可解除极域输入锁（`UnlockInput.dll`）并丢弃教师端注入的合成键鼠输入（`InputGuard.dll`）
- **托盘常驻**：最小化不占任务栏，悬浮显示文字
- **崩溃诊断**：完整寄存器 + 栈回溯写入日志

### 快捷键

| 快捷键 | 功能 |
|--------|------|
| <kbd>Alt</kbd>+<kbd>C</kbd>（双击） | 强制结束当前焦点窗口进程 |
| <kbd>Alt</kbd>+<kbd>W</kbd> | 最小化顶层窗口 |
| <kbd>Alt</kbd>+<kbd>B</kbd> | 唤起主界面 |

---

## 内置 DLL 注入面板

DLL 以 RCDATA 资源内嵌在工具包 EXE 中，运行时释放到 `%LOCALAPPDATA%\MythwareToolkit\payload`，通过远程线程 `LoadLibrary` 注入 `StudentMain.exe`（32 位），`FreeLibrary` 卸载；勾选 / 取消即注入 / 卸载，极域重启后自动补注入。

| 控件 | 模块 | 默认 | 作用 | 日志（`%TEMP%`） |
|---|---|---|---|---|
| 2000 | `ProcAlert.dll` | 开 | 创建进程报警 / 弹窗审批 + 洪泛熔断 | `create_proc_alert_log.txt` |
| 2001 | `BlockCreateProc.dll` | 开 | 禁止创建进程（直接拒绝） | `block_create_proc_log.txt` |
| 2002 | `UnlockInput.dll` | 开 | 解除输入锁定（驱动锁 / 鼠标钳制 / 新钩子） | `unlock_input_log.txt` |
| 2003 | `InputGuard.dll` | 开 | 禁止输入注入（丢弃合成键鼠输入） | `input_guard_log.txt` |
| 2004 | `BlockKill.dll` | 开 | 禁止结束极域进程（防杀） | `block_kill_log.txt` |
| 2005 | `BroadcastCtrl.dll` | 开 | 广播窗口控制 + 黑屏窗口进程内保护 | `broadcast_ctrl_log.txt` |
| 2006 | `HideCapture.dll` | 开 | 隐藏窗口 / 反截屏（极域截屏只能看到桌面） | `hide_capture_log.txt` |

> 每个模块的详细行为、实现原理与注意事项见下文各节。`ProcAlert` 与 `BlockCreateProc` 定位互斥（审批放行 vs 一律拒绝），按需二选一。
> DLL 源码位于 `dll/src/`，由 `dll/build.sh` 编译到 `res/*.dll` 再打入资源。

---

## 广播窗口控制（BroadcastCtrl.dll v2）

- **完全不依赖 1004 控件**：不模拟点击极域广播窗口自带的 1004「全屏 / 还原」按钮，也不发 `WM_COMMAND 1004`；窗口化 / 全屏化 / 内容缩放全部由 DLL 自主完成（极域的 1004 控件原样留在窗口上，本改版不碰它）。
- **自动接管**：广播窗口出现即被接管并**自主窗口化**（约 1280×800 居中、非置顶、带标题栏按钮与系统菜单）。
- **右键系统菜单**：全屏化（全屏 + 置顶，内容铺满）/ 窗口化（非全屏、非置顶，内容等比居中）/ 销毁窗口（`IDM_BC_FULLSCREEN 0xFF01` / `IDM_BC_WINDOWED 0xFF02` / `IDM_BC_DESTROY 0xFF00`）；窗口属性 `HiddenMenuAdded` 与黑屏逻辑互斥。
- **Esc 双向切换**：窗口化非置顶 ↔ 全屏置顶（独立线程 `WH_KEYBOARD_LL` 低级键盘钩子，焦点在广播窗口或子控件上生效，吞掉按键避免应用误关窗）。
- **内容等比缩放**：接管时采集所有后代窗口相对客户区的归一化布局，主内容子窗口按 16:9 居中适配，按钮等控件保持原像素尺寸按比例定位；全屏时铺满、窗口化时居中留边，不再显示不全。
- **抗应用重申**：MinHook 拦截应用把广播窗口拉回全屏 / 置顶、把内容子窗口拉回全屏尺寸的调用，并改写为归一化后的期望矩形。
- **焦点防抢占**：广播窗口被窗口化 / 最小化后，极域还会在进程内反复调 `SetForegroundWindow` / `ShowWindow(SW_SHOW)` / 不带 `SWP_NOACTIVATE` 的 `SetWindowPos` 把焦点抢回来——已全部拦截或改写（窗口化/最小化状态拦截 `SetForegroundWindow`、激活型 `ShowWindow` 改为不激活显示、`SetWindowPos` 自动补 `SWP_NOACTIVATE`，最小化窗口不会被拉起）；用户切到全屏（Esc / 菜单）后放行，极域前台自己属正常行为。日志前缀 `[Focus]`。
- **日志**：`%TEMP%\broadcast_ctrl_log.txt`，前缀 `[Adopt] [Windowed] [Fullscreen] [Layout] [Guard] [Menu] [Esc] [BlackGuard] [Unload]`。
- **统一入口与卸载**：注册消息 `BroadcastCtrl.Toggle`（`1=窗口化 / 2=全屏 / 0=未接管`）；卸载前发 `BroadcastCtrl.Unload`，返回 `0x1234` 后再 `FreeLibrary`，窗口恢复极域原样、菜单与属性清除、模块真正卸载。
- **正常退出自动清理**：程序退出（托盘 / 悬浮窗 / 退出对话框，所有路径）时会把仍驻留在极域进程里的全部注入 DLL 逐个卸载（BroadcastCtrl 先走 `BroadcastCtrl.Unload` 自清理还原窗口，再 `FreeLibrary`），极域恢复原生状态，不留后驻模块。
- **工具包侧不再自带兜底**：原版「广播窗口化」是给广播窗口发 `WM_COMMAND 1004` 模拟点击极域自带按钮，会与 DLL 接管冲突，已彻底停用（`FallbackToggleBroadcast` 已删除）；DLL 未注入时点主界面开关只提示先勾选「广播窗口控制」。注入面板控件 2005 勾选/取消即注入/卸载。

---

## 隐藏窗口 / 反截屏（HideCapture.dll）

> 注意：这**不是**给工具包自己的窗口设防截屏（那是主界面 / 悬浮窗用的 `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`），
> 而是注入极域学生端后，**让极域截到的画面只剩桌面**——老师那边看到的是一张干净的桌面（壁纸 + 桌面图标 + 任务栏），
> 你台上开着什么窗口、聊天窗口、命令行，统统不出现在截屏里；不是黑屏，也不是让截屏失败。

- **效果**：极域发起截屏（取屏幕 DC → `BitBlt` / `StretchBlt` 拷画面）时，拿到的是 DLL 预先画好的一张“完整桌面”位图：
  壁纸、桌面图标、底部任务栏（开始按钮 / 应用图标 / 托盘时钟）都在，就像用户回到了桌面一样——**画面正常、看不出破绽，但没有任何打开的窗口**。
  它不会像老 AntiMonitor 那样让老师端黑屏或截屏异常，因此也不容易被发现。
- **实现原理（8 处 API 重定向）**：用 MinHook 挂 `gdi32!BitBlt`、`StretchBlt`、`CreateDCA`、`CreateDCW`、`DeleteDC` 与
  `user32!GetDC`、`GetWindowDC`、`GetDCEx`；凡是对“屏幕 / 桌面”取 DC 的请求（`GetDC(NULL)`、`GetDC(GetDesktopWindow())`、
  `GetWindowDC`、`GetDCEx`、`CreateDC("DISPLAY")` 等）统一返回缓存的**伪造桌面 DC**；`DeleteDC` 碰到伪造 DC 直接返回成功
  （不真正释放，防止被截屏代码删掉）；`BitBlt` / `StretchBlt` 放行，让截屏代码从伪造 DC 里拷走的就是桌面画面。
- **伪造桌面怎么画**：
  1. 优先 `PrintWindow(Progman, PW_CLIENTONLY | PW_RENDERFULLCONTENT)` 把真实桌面（壁纸 + 图标）原样渲染进伪造 DC——
     `Progman` 的渲染树只有壁纸和 `SHELLDLL_DefView / SysListView32` 图标列表，普通窗口是独立的 DWM 表面不会被画进来，
     天然满足“截得到桌面图标、截不到任何窗口”；
  2. 失败时回退：自绘壁纸位图，再向桌面图标列表 `SysListView32` 发 `WM_PRINTCLIENT` 让系统把图标画上来（兼容 Win7）；
  3. 再对 `Shell_TrayWnd` 做 `PrintWindow`，把真实任务栏（开始按钮 / 应用图标 / 托盘时钟）原样贴进伪造 DC，不做任何遮挡修饰。
- **防递归**：建伪造 DC 的过程本身也要调 `GetDC` / `PrintWindow`，用 TLS 标志标记“正在构建”，避免再次进入 detour 死循环。
- **使用**：注入面板勾选（控件 2006）即注入生效，默认开启；取消勾选会远程 `FreeLibrary`，极域截屏立刻恢复真实画面。
- **日志**：`%TEMP%\hide_capture_log.txt`，前缀 `[Init]`（`HideCapture installed, hooks=8`、`Fake desktop DC built WxH`、`Desktop rendered via PrintWindow(Progman)`）、`[Taskbar]`（`composited at (...)`）。
- **与另外两个“反截屏”的区别**（别混淆）：

  | 名称 | 生效位置 | 作用 |
  |---|---|---|
  | 工具包「防止截屏」开关 / 悬浮窗防截屏 | 工具包进程自身窗口 | 给窗口挂 `WDA_EXCLUDEFROMCAPTURE`，教师端截屏里看不到工具包窗口 |
  | `BroadcastCtrl.dll` 黑屏保护 | 极域进程内 | 黑屏窗口改成可拖动普通窗口，并拦截应用把窗口拉回全屏 |
  | `HideCapture.dll` 隐藏窗口 | 极域进程内 | 极域发起截屏时只能拿到桌面画面，台上所有窗口（含聊天、浏览器等）都不入镜 |

---

## 进程创建拦截与审批（BlockCreateProc.dll / ProcAlert.dll）

两个 DLL 都挂同一组进程创建 API（`kernel32!CreateProcessW / CreateProcessA / WinExec`、`shell32!ShellExecuteW / ShellExecuteExW`），定位不同、建议二选一：

### BlockCreateProc.dll —— 一律拒绝

- 5 个 API 被 hook 后直接 `SetLastError(ERROR_ACCESS_DENIED)` 并返回失败：极域想远程运行任何程序 / 脚本都会被拦下，连弹窗都不会有。
- 日志：`%TEMP%\block_create_proc_log.txt`（`[时间] [API] Blocked[: 命令行]`）。

### ProcAlert.dll —— 弹窗审批 + 洪泛熔断

- 每次创建请求先在调用线程弹**置顶审批框**，完整显示：来源 API、可执行文件、命令行、工作目录、调用 PID+TID；点【是】才真正创建，点【否】拦截。
- 弹窗在钩子调用线程内同步阻塞——不做决定就不返回，进程创建被真正卡住；同一时刻只允许一个审批弹窗（单飞）。
- **洪泛熔断**：弹窗开启期间其它线程的创建请求不再排队弹窗，直接拒绝并计数；5 秒内累计 3 次自动拒绝即熔断，30 秒内一律拒绝（不再弹窗，防止进程创建风暴把机器弹卡死），30 秒后自动恢复审批。
- 日志：`%TEMP%\create_proc_alert_log.txt`。

---

## 输入相关（UnlockInput.dll / InputGuard.dll）

### UnlockInput.dll —— 解除输入锁定

- 注入极域进程后用 MinHook 挂 7 个 `user32` API：
  - `BlockInput` → 恒返回 `TRUE`，但不真正锁输入；
  - `ClipCursor` → 强制转调原始函数并传 `NULL`，任何鼠标钳制请求都变成解除钳制；
  - `SetWindowsHookExA / W` → 返回 `NULL` + `ERROR_ACCESS_DENIED`，阻止极域再安装新钩子；
  - `SetFocus` / `SetActiveWindow` / `SwitchToThisWindow` → 只拦「目标是已窗口化或最小化的广播/黑屏窗口」的调用（返回 `NULL` / 吞掉），焦点留在你正在用的窗口，打字不会再飞进广播窗口；全屏时完全放行。识别依据：`HiddenMenuAdded` / `SealBlackWindowed` 属性或已知窗口标题。
- 安装完成后立即调原始 `BlockInput(FALSE)` / `ClipCursor(NULL)`，解除注入那一刻已经生效的输入锁与鼠标限制。
- 已移除 v1 的“低级键盘钩子吞物理键 + SendInput 重发 + 500ms 看门狗”（经逆向验证对解锁无效，反而带来丢键 / 延迟）。
- 与「屏蔽本地键鼠」（CIM2 / 浮冰客户端自己的低级钩子，属于服务端远程控制功能）互不冲突。
- 日志：`%TEMP%\unlock_input_log.txt`（`[FocusGuard]` 前缀，按秒节流）。
- 注意：`ShowWindow` / `SetWindowPos` / `SetForegroundWindow` 的焦点防护由 BroadcastCtrl.dll 负责——同一进程内两个 MinHook 实例挂钩同一 API，卸载顺序不一致会写坏入口字节导致极域进程崩溃，因此两 DLL 严格分工、互不重叠。

### InputGuard.dll —— 禁止输入注入

- 原 AntiMonitor 拆分重写，只负责拦截“合成输入”：hook `user32!SendInput`（返回 0 = 丢弃 0 个事件）、`mouse_event`、`keybd_event`，并 `SetLastError(ERROR_ACCESS_DENIED)`；教师端通过这些 API 注入的键鼠操作全部无效。
- 彻底删除了老 AntiMonitor 的取屏拦截（`GetDesktopWindow` / `CreateDCW`）——那正是导致老师端黑屏的祸根；反截屏现在交给 `HideCapture.dll`。
- 日志：`%TEMP%\input_guard_log.txt`。

---

## 禁止结束进程（BlockKill.dll）

- **作用**：防杀——阻止教师端 / 任务管理器 / 任意进程结束极域学生端（以及受保护进程）。注意它防的是“结束进程”，不是解除黑屏窗口。
- **实现**：hook `kernel32!TerminateProcess`（直接 `ERROR_ACCESS_DENIED` 失败）与 `kernel32!OpenProcess`（只拦带 `PROCESS_TERMINATE` 权限的打开请求，普通查询权限放行，避免影响正常的进程枚举）；默认全局保护，`ShouldProtect()` 预留了按 PID 白名单精细控制的入口。
- **日志**：`%TEMP%\block_kill_log.txt`。

---

## 自动退出黑屏（黑屏窗口化 + BlackGuard）

- 不再隐藏 / 结束黑屏窗口，而是改造成带标题栏按钮的普通窗口：
  `WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX|WS_MAXIMIZEBOX|WS_THICKFRAME`，非全屏、非置顶，居中约 1280×800。
- Esc 在「窗口化非置顶 ↔ 全屏置顶」间切换（低级键盘钩子，见 `src/mythware.cpp`）。
- 黑屏窗口内容子窗口同样按归一化布局随客户区缩放（工具包侧 `BC_LAYOUT` / `BcLayoutApply`）。
- 进程内 BlackGuard（位于已注入的 `BroadcastCtrl.dll`）按 `SealBlackWindowed` 属性拦截应用对黑屏窗口的 `SetWindowLongW/A(GWL_STYLE/GWL_EXSTYLE)` 与 `SetWindowPos(HWND_TOPMOST/满屏尺寸)`，直接改写为保持窗口化非置顶；工具包主程序再以 40ms 定时器兜底（含最小化保护、标题栏拖动 / 缩放位置记忆）。
- 低级键盘 / 鼠标钩子线程改为持有消息循环的常驻钩子，不会拖住整条钩子链。

---

## Z 序置顶：运行时 UIAccess

- 原版靠 `uiAccess="true"` 清单 + 自签名 + `Program Files` 部署，多数电脑会弹“从服务器返回了一个参照”；现三个 manifest 的 `uiAccess` 全部改为 `false`，不需要签名 / 证书 / 安装脚本。
- `src/uia_topmost.cpp`：**Windows 8 及以上**启动时自动走“管理员 → SYSTEM 辅助阶段（`--uia-sys=<PID>`）→ 复制管理员令牌并置 `TokenUIAccess=TRUE` → `--uia-final`”，窗口进入最高 Z 序分层 `ZBID_UIACCESS`，普通置顶即可压过极域全屏广播 / 黑屏与任务管理器。
- **Windows 7 及以下**没有 Z 序分层，普通 `HWND_TOPMOST` 本身就是最顶层，自动跳过令牌流程。
- 首次启动需要管理员权限：实验室关闭 UAC 时默认即管理员；开启 UAC 时会请求一次提权，取消则回退普通置顶。
- 当前置顶档位记录在启动信息里（系统菜单「显示程序日志」→ `%TEMP%\ToolkitLog.txt` 可查看“置顶模式：”）。

---

## 使用教程

### 直接运行（免安装、免签名、免证书）

下载或自行构建 `bin/MythwareToolkit.v1.3.2-Seal.x86.exe`（或 `bin/pkg/` 下的同名发布文件），放到**任意位置双击运行**即可；

- 极域学生端 `StudentMain.exe` 是 32 位，内置 DLL 注入面板只在 **x86** 构建中生效，请使用 x86 版本；
- 不再需要 `deploy.bat`、证书或复制到 `C:\Program Files\`；
- 首次启动若弹出 UAC 提权请求，允许后即进入 UIAccess 置顶；取消则按普通置顶运行。

### 广播窗口与黑屏

- 极域广播出现后窗口自动变为可拖动 / 缩放的普通窗口；按 <kbd>Esc</kbd> 或右键标题栏系统菜单（全屏化 / 窗口化 / 销毁窗口）切换；主界面「广播窗口化 / 广播全屏化」开关（及悬浮窗中键）会向 DLL 发 `BroadcastCtrl.Toggle` 完成同样切换。
- 黑屏窗口同理：Esc 在窗口化与全屏置顶间切换，主界面「退出黑屏」与悬浮窗右键均可操作。

---

## 构建

```bat
:: 1) 注入 DLL（32 位 MinGW + MinHook）→ 输出到 res\*.dll
cd dll
bash build.sh

:: 2) 工具包主体（本仓库发布产物为 x86；x64 可自行编译，但 32 位注入面板只在 x86 生效）
cd ..
scripts\build.bat x86
::    NOPAUSE=1 不暂停；SIGN=1 额外执行签名（默认免签名）

:: 3) 字面量编码检查
python scripts\check_literals.py
```

- 也可用 `Makefile`：`mingw32-make ARCH=x86`（或 `ARCH=x64`、`ARCH=x86 portable`）。
- 依赖：32 位 MinGW-w64（`i686-w64-mingw32-g++` / `gcc`、`windres`）；MinHook 已内置于 `dll/minhook`（见 `dll/minhook/LICENSE.txt`）。详见 [DEV.md](DEV.md)。

---

## 目录结构

```
极域工具包-魔改版/
├── src/                 工具包源码（14 个 .cpp：主界面/极域控制/广播窗口/反截屏/注入面板/UIAccess 置顶等）
├── include/             头文件（globals.h、version.h、payload.h、uia_topmost.h 等）
├── dll/
│   ├── src/             7 个注入 DLL 源码（BroadcastCtrl.cpp 等）
│   ├── minhook/         内置 MinHook（BSD 2-Clause）
│   └── build.sh         DLL 构建脚本（i686-w64-mingw32-g++）
├── res/                 资源：图标、manifest、内嵌 DLL / EXE、resource.rc
├── scripts/             build.bat / package.bat / check_literals.py 等
├── bin/                 编译产物（MythwareToolkit.v1.3.2-Seal.x86.exe 与 bin/pkg/）
├── Makefile
├── README.md            本文件
├── CHANGELOG.md         更新日志
├── DEV.md               开发者文档
├── 海豹魔改版说明.md     本改版的集成说明与验证记录
└── 使用说明.txt          简明使用说明
```

---

## 附录

<details>

### 防止教师端强制关机

删除极域目录下的 `Shutdown.exe` 即可。

### 命令行解除极域U盘限制

CMD：
```powershell
sc stop TDFileFilter
sc delete TDFileFilter
```

PowerShell（CMD被禁用时）：
```powershell
cd C:\Windows\System32\
.\sc.exe stop TDFileFilter
.\sc.exe delete TDFileFilter
```

### 学生机房管理助手的软件黑名单（v10.1）

进程名包含这些词就会蓝屏（加粗的匹配进程名+窗口名）：

vmware、VirtualBox、Virtual PC、**虚拟机**、**电子教室**、ProcView、IceSword、Procmast.exe、**toolkit_32-bits.exe**、rstray.exe、PFW.exe、FTCleaner.exe、Wsyscheck.exe、XueTr.exe、prom.exe、ProcessX.exe、pchunter、**Killer.exe**、procmgr.exe、ProcessHacker.exe、killcontrol、PowerTool32.exe、360taskmgr、YtWinAst、KVFWMain.exe、ECQ-PS.exe、SnipeSword、procexp、**MsgFlood.exe**、ProcessOVER、procdeal、**多桌面**、**任务管理**、**进程**、Prayaya、dexpot.exe、vdeskman.exe、mdesk.exe、**virtualdesk**、multideskt.exe、VirDsk.exe、IDesktop.exe、YtMDesk.exe、coon.exe、zmqh.exe、DexpotProPortable.exe、Desktops.exe、wisedesktop.exe、DESKTOP.exe、Vdesktop.exe、MagicDesktop.exe、multidesktop.exe、**weRs0cqa**（蓝屏时还会自动杀掉该名进程）、RegWX64.exe、QQPCNetFlow.exe、BDMANetLimiter.exe、netmon.exe、360netman.exe、HelloTeacher.exe、EHacker.exe、PowerTool64.exe、zydesk.exe、perfmon.exe、**吾爱破解**、**极域**、prcview.exe、processlasso.exe、netfuke.exe、**去除控制**、**课堂狂欢器**、**课堂工具**、fuckmythware、SpecialSet.exe、JiYuTrainer.exe、skieskiller、WindowsKernelExplorer.exe、msconfig.exe、iu杀毒、**窗口拓印**

此外任务管理器会触发独特的锁定蓝屏界面。

### 助手临时密码算法（v9.x ~ v12.0）

1. 10.0 前：首位为 8，后面为 `16 × (年 × 91 + 月 × 13 + 日 × 57)`
2. 10.0 ~ 11.0：上面结果 +11
3. 11.0 ~ 11.06 首个发布版：`年 × 789 + 月 × 123 + 日 × 456 + 111`
4. 11.06 第三版 ~ 12.0：`(月 × 159 + 日 × 357 + 计算机名末位 ASCII × 258)` 转 7 进制

使用本程序的"动态密码计算器"可直接计算。

### 在线生成机房助手密文（v7.2 ~ v9.98）

访问 [try.dot.net](https://try.dot.net/)，运行以下 C# 代码，将输出写入注册表 `HKEY_CURRENT_USER\Software:n`（REG_SZ），机房助手密码立即更改：

```csharp
using System;
using System.Security.Cryptography;
using System.Text;
using System.IO;

public class Program
{
    public static void Main()
    {
        string string_3 = "12345678"; // 改成你的密码
        string value = "C:\\WINDOWS";
        string s = value.Substring(0, 8);
        string s2 = value.Substring(1, 8);
        DESCryptoServiceProvider desc = new DESCryptoServiceProvider();
        desc.Key = Encoding.UTF8.GetBytes(s);
        desc.IV = Encoding.UTF8.GetBytes(s2);
        MemoryStream ms = new MemoryStream();
        CryptoStream cs = new CryptoStream(ms, desc.CreateEncryptor(), CryptoStreamMode.Write);
        StreamWriter sw = new StreamWriter(cs);
        sw.Write(string_3); sw.Flush(); cs.FlushFinalBlock(); ms.Flush();
        string enc = Convert.ToBase64String(ms.GetBuffer(), 0, (int)ms.Length);
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < enc.Length; i++) sb.Append((char)(enc[i] - 10));
        MD5CryptoServiceProvider md5 = new MD5CryptoServiceProvider();
        byte[] hash = md5.ComputeHash(Encoding.Default.GetBytes(sb.ToString()));
        sb.Clear();
        for (int i = 0; i < hash.Length; i++) sb.Append(hash[i].ToString("x2"));
        Console.WriteLine(sb.ToString().Substring(10));
    }
}
// 期望输出：8a29cc29f5951530ac69f4（v9.99 以上为 8a29cc29f5951530ac69）
```

### 重要提醒

从 `1.3.2-Seal` 起三个 manifest 的 `uiAccess` 已全部改为 `false`，置顶改由运行时 UIAccess 令牌完成，**不再需要签名或安装证书**，正常情况不会出现“从服务器返回了一个参照”弹窗。

如果仍遇到该弹窗（例如手动改回了旧 manifest 或使用了旧版文件），可运行 `scripts\sign.bat` 临时签名，或导入 `cert\` 下的证书后重试；更推荐直接使用 `bin\` 下的新版产物。机房环境建议关闭 UAC。

</details>

---

## 与上游主仓库的关系

- 本仓库是 [BengbuGuards/MythwareToolkit](https://github.com/BengbuGuards/MythwareToolkit)（v1.3.2）的海豹魔改分支：保留原版署名与 Q 群，在此基础上加入 7 个 32 位注入 DLL、BroadcastCtrl.dll v2、自动退出黑屏（黑屏窗口化）与运行时 UIAccess 置顶等改动。
- 本地 git 已配置 `upstream` 指向主仓库，后续可用 `git fetch upstream` 查看 / 合并上游更新；`origin` 指向本仓库。

## 致谢与署名

- **上游主仓库**：[BengbuGuards/MythwareToolkit](https://github.com/BengbuGuards/MythwareToolkit)（v1.3.2）—— 小流汗黄豆 & Jsenn123
- **海豹魔改版**：DLL 注入增强、BroadcastCtrl.dll v2、自动退出黑屏、运行时 UIAccess 置顶、字面量编码适配等
- **MinHook**：Tsuda Kageyu，BSD 2-Clause，见 `dll/minhook/LICENSE.txt`
- 交流反馈 Q 群：828869154
