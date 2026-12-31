# MythwareToolkit-Seal · 极域工具包 海豹魔改版

> **[更新日志](CHANGELOG.md)** | **[开发者文档](DEV.md)** | **[海豹魔改版说明](海豹魔改版说明.md)**

> 有问题请加 Q 群：828869154

在原版 [BengbuGuards/MythwareToolkit](https://github.com/BengbuGuards/MythwareToolkit)（v1.3.2，作者小流汗黄豆 & Jsenn123）基础上做的魔改：内置 7 个 32 位注入 DLL，广播窗口和黑屏出现就直接窗口化接管，反截屏、进程审批、输入保护这些也一并塞了进去。

版本号 `1.3.2-Seal`，产物在 `bin/MythwareToolkit.v1.3.2-Seal.x86.exe`（32 位，免安装、免签名）。

---

## 界面展示

![主界面](docs/mainwindow.png)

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
| | | 悬浮窗 |
| | | 黑屏窗口控制 |
| | | DLL注入功能（7 个模块开关） |

### 悬浮窗

| 操作 | 功能 |
|------|------|
| 左键 | 显示/隐藏主界面 |
| 中键 | 广播窗口化/全屏化切换 |
| 右键菜单 | 打开面板 · 退出黑屏 · 最小化焦点窗口 · 杀掉极域 · 杀机房助手 · 解禁系统程序 · 退出 |

### 快捷键

| 快捷键 | 功能 |
|--------|------|
| <kbd>Alt</kbd>+<kbd>C</kbd>（双击） | 强制结束当前焦点窗口进程 |
| <kbd>Alt</kbd>+<kbd>W</kbd> | 最小化顶层窗口 |
| <kbd>Alt</kbd>+<kbd>B</kbd> | 唤起主界面 |

### 安全保护

- **防杀进程**：启动即开启，任务管理器结束不了
- **防截屏**：主界面、悬浮窗、弹窗、菜单对教师端监控不可见；更进一步，`HideCapture.dll` 能让极域截屏只能截到桌面（见下文）
- **托盘常驻**：最小化不占任务栏
- **崩溃诊断**：寄存器 + 栈回溯写日志
- **退出有确认**：托盘「关闭程序」和悬浮窗「退出」都会先弹确认，确认后自动卸载全部注入 DLL，极域恢复原样

---

## DLL 注入面板

7 个 DLL 以资源形式内嵌在 exe 里，运行时释放到 `%LOCALAPPDATA%\MythwareToolkit\payload`，远程线程 `LoadLibrary` 注入学生端 `StudentMain.exe`（32 位），取消勾选即 `FreeLibrary` 卸载，极域重启后按当前勾选自动补注入。

| 模块 | 默认 | 干什么 | 日志（%TEMP%） |
|---|---|---|---|
| `ProcAlert.dll` | 开 | 创建进程前弹置顶审批框，点「是」才放行；带洪泛熔断 | `create_proc_alert_log.txt` |
| `BlockCreateProc.dll` | **关** | 禁止极域创建任何进程（静默拒绝） | `block_create_proc_log.txt` |
| `UnlockInput.dll` | 开 | 解除输入锁定，勾选时自动联动解键盘锁 + 解鼠标限制 | `unlock_input_log.txt` |
| `InputGuard.dll` | 开 | 丢弃教师端注入的合成键鼠输入 | `input_guard_log.txt` |
| `BlockKill.dll` | 开 | 防杀，拦 `TerminateProcess` / `OpenProcess` | `block_kill_log.txt` |
| `BroadcastCtrl.dll` | 开 | 广播窗口控制 + 黑屏窗口保护 | `broadcast_ctrl_log.txt` |
| `HideCapture.dll` | 开 | 极域截屏只能截到桌面 | `hide_capture_log.txt` |

几点说明：

- 极域没开的时候照样能勾/取消，开关会被记住，极域启动后自动生效（旧版点不动的 bug 已修）
- `ProcAlert`（弹窗审批）和 `BlockCreateProc`（全拒）定位互斥，按需二选一
- `ProcAlert` 的审批框是 CBT Hook + 窗口子类化实现的真置顶，压得过极域全屏

---

## 广播窗口化 / 黑屏窗口控制

**广播窗口**（BroadcastCtrl.dll）：

- 广播窗口一出现就被接管成普通窗口（约 1280×800、非置顶、带标题栏按钮），内容子窗口 16:9 等比缩放，可拖动 / 缩放 / 最小化
- <kbd>Esc</kbd> 或右键标题栏菜单在「窗口化 ↔ 全屏置顶」间切换；极域反复想把窗口拉回全屏、抢回焦点的调用都被拦掉
- DLL 没注入时点「广播窗口化」按钮会退回原版方案：给极域自带的 1004「全屏/还原」按钮发消息。这个兜底**只在手动点按钮时触发**，不会检测到广播窗口就自动发，避免和 DLL 接管打架

**黑屏窗口**：

- 主界面「黑屏窗口控制」默认开启，教师端黑屏一出现就变成普通窗口，Esc 切换全屏/窗口
- 进程内 BlackGuard（BroadcastCtrl.dll 里）拦应用把窗口拉回全屏，工具包 40ms 轮询兜底

**反截屏**（HideCapture.dll）：

- 极域发起截屏时，DLL 挂掉 `BitBlt` / `GetDC` 等 8 个取屏 API，返回一张提前画好的「干净桌面」（壁纸 + 图标 + 任务栏，用 `PrintWindow(Progman)` 画的，看不出破绽）
- 不是黑屏、不是截屏失败，老师那边看起来就是你回到了桌面

---

## 使用教程

下载 `bin/MythwareToolkit.v1.3.2-Seal.x86.exe` 放任意位置双击即可。注意**必须用 x86 构建**——注入面板只对 32 位的学生端进程生效。

- 不需要签名、证书、deploy.bat，也不弹「从服务器返回了一个参照」
- 置顶分两档：Win8 及以上启动时自动借 SYSTEM 令牌开 UIAccess，窗口进最高 Z 序分层，压得过极域全屏；Win7 及以下普通置顶
- 首次启动可能请求一次管理员权限（UIAccess 需要），取消则回退普通置顶

## 构建

```bat
:: 1) 注入 DLL（32 位 MinGW + MinHook）→ res\*.dll
cd dll
bash build.sh

:: 2) 工具包主体
cd ..
scripts\build.bat x86
::    NOPAUSE=1 不暂停；也可以用 mingw32-make ARCH=x86

:: 3) 字面量编码检查
python scripts\check_literals.py
```

依赖 32 位 MinGW-w64（`i686-w64-mingw32-g++`、`windres`），MinHook 内置于 `dll/minhook`。详见 [DEV.md](DEV.md)。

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

</details>

---

## 与上游的关系 / 致谢

- 本仓库是 [BengbuGuards/MythwareToolkit](https://github.com/BengbuGuards/MythwareToolkit)（v1.3.2）的魔改分支，保留原版署名与 Q 群；`upstream` 远程已配置，`git fetch upstream` 可同步上游更新
- 另有一个轻量分支思路的 [MythwareToolkit-Fix](https://github.com/qsqqsy114514/MythwareToolkit-Fix)：不加注入 DLL，只把原版的 UIAccess 清单置顶换成动态 Z 序 + 轮询兜底，想要“原版手感 + 免签名置顶”的可以用那个
- **上游**：小流汗黄豆 & Jsenn123　·　**魔改**：海豹　·　**MinHook**：Tsuda Kageyu（BSD 2-Clause，见 `dll/minhook/LICENSE.txt`）
- 交流反馈 Q 群：828869154
