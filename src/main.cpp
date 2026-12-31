// main.cpp — 程序入口 WinMain + 主窗口消息处理 + 托盘图标 + 内嵌工具启动
#pragma GCC optimize(3)

#include "globals.h"
#include "version.h"
#include "psd.h"
#include "floating.h"
#include "ui.h"
#include "payload_ui.h"
#include "payload.h"
#include "uia_topmost.h"
#undef UNICODE
#undef _UNICODE

// 全局变量定义
std::string     sOutPut;
HHOOK           kbdHook, mseHook;
HWND            hwnd, focus, hBdCst;
HWND            BtAbt, BtKmw, TxOut, TxLnk, BtTop, BtCur, BtKbh, BtSnp, BtWnd;
NOTIFYICONDATA  icon;
HMENU           hMenu;
HFONT           hFont;
int             width = 528, height = 330, w, h, mwSts;   // v1.3-新版同款尺寸
bool            asking = false, ask = false, closingProcess = false;
DWORD           error = -1;
POINT           p, pt;
HANDLE          thread, mouHook, keyHook;
UINT            WM_TASKBAR;
RunLevel        eLevel;
LPCSTR          MythwareFilename = "StudentMain.exe";
VBRandomEngine  VBMath;

NTSTATUS (NTAPI *NtSuspendProcess)(IN HANDLE Process);
NTSTATUS (NTAPI *NtResumeProcess)(IN HANDLE Process);

// 底部状态栏（msctls_statusbar32）分两格：part 0 左格=操作结果/提示，part 1 右格=极域状态。
// 状态栏不认 SetWindowText（只会改窗口标题文本，不会刷新格子），必须用 SB_SETTEXT。
void SetStatusText(const char* text) {
    if (!TxOut || !IsWindow(TxOut)) return;
    SendMessage(TxOut, SB_SETTEXT, 0, (LPARAM)(text ? text : ""));
}

static std::string helpText = AS("极域工具包 V1.3.2 海豹魔改版（内置 DLL 注入增强）\n"
"原版：小流汗黄豆 & Jsenn123 | 海豹魔改\n\
1. 快捷键：Alt+C双击杀掉当前进程，Alt+W最小化顶层窗口，Alt+B唤起主窗口\n\
2. 悬浮窗：左键打开主面板，中键切换广播窗口化/全屏化，右键快捷菜单，可拖拽移动\n\
3. 最小化隐藏到托盘：左键双击打开主界面，右键调出菜单\n\
4. 解禁工具可解禁Chrome和Edge的小游戏；提示失败多为无权限或注册表键值不存在\n\
5. 解键盘锁对Ctrl+Alt+Del无效时，重新勾选即可\n\
6. 启动时附加 -s 或 /s 命令行可以System权限启动\n\
7. MeltdownDFC为冰点还原密码破解工具，crdisk为其他保护系统删除工具（慎用！）\n\
8. “DLL注入功能”面板默认开启注入模块（仅注入极域学生端进程），可自由勾选增删，\n\
   极域重启后自动按当前勾选补注入；广播窗口化/黑屏窗口化均由注入DLL接管，\n\
   窗口化后可拖动/缩放/最小化，按【Esc】在全屏置顶与窗口化之间切换；\n\
   DLL 未注入时点「广播窗口化」自动改用原版 1004 按钮兜底（仅手动触发，不自动发消息）\n\
9. Win8及以上启动时自动借SYSTEM令牌开启UIAccess置顶（免清单免签名），\n\
   可压过极域全屏广播/黑屏；Win7及以下为普通置顶");

// ── 解除网络限制：后台执行 + 完成回报 ────────────────────────
// 融合版原来在按钮里 runas 重新拉起自身 -net，然后只写一句“正在解除网络限制...”
// 就不管了：隐藏子进程干完活没人回报，界面永远停在“正在解除”。
// 现在：已提权 → 本进程后台线程直接做；未提权 → runas 子进程并等它结束再回报。
#define WM_APP_NETUNLOCK_DONE (WM_APP + 0x52)

static volatile LONG g_netUnlockBusy    = 0;   // 1=正在执行
static volatile LONG g_netUnlockDone    = 0;   // >=0 生效动作数；-1 外部子进程已结束；-2 等待超时
static ULONGLONG     g_netUnlockStart   = 0;

static DWORD WINAPI NetUnlockThreadProc(LPVOID param) {
    HANDLE child = (HANDLE)param;
    if (child) {
        DWORD w = WaitForSingleObject(child, 30000);
        CloseHandle(child);
        g_netUnlockDone = (w == WAIT_OBJECT_0) ? -1 : -2;
    } else {
        g_netUnlockDone = RemoveNetworkRestrictionsEnhanced(NULL);
    }
    InterlockedExchange(&g_netUnlockBusy, 0);
    PostMessage(hwnd, WM_APP_NETUNLOCK_DONE, 0, 0);
    return 0;
}

static bool SetupTrayIcon(HWND m_hWnd, HINSTANCE hInstance) {
    icon.cbSize = sizeof(NOTIFYICONDATA); icon.hWnd = m_hWnd; icon.uID = 0;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon.uCallbackMessage = WM_USER + 3;
    icon.hIcon = LoadIcon(hInstance, "MAINICON");
    strcpy(icon.szTip, UA("明天会更好"));  //托盘图标显示文字
    return 0 != Shell_NotifyIcon(NIM_ADD, &icon);
}

// ── 退出确认：所有退出路径（托盘“关闭程序”、悬浮窗右键“退出”）统一走这里 ──
// 旧版点一下就直接退了，误触代价高（退出会卸载全部注入 DLL、黑屏窗口化失效）。
bool ConfirmExit(void) {
    int id = MessageBox(hwnd, UA("确定要退出极域工具包吗？\n\n退出时会自动卸载注入极域的全部 DLL。"),
                        UA("退出确认"), MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON2 |
                        MB_SETFOREGROUND | MB_TOPMOST);
    LOG_INFO("ConfirmExit -> %s", id == IDOK ? "yes" : "no");
    return id == IDOK;
}

static void RunEmbeddedExe(int resId, LPCSTR exeName) {
    LOG_INFO("RunEmbeddedExe resId=%d name=%s", resId, exeName);
    DWORD dwPID = GetProcessIDFromName(exeName);
    if (dwPID) { LOG_INFO("%s already running (pid=%lu)", exeName, dwPID); return; }
    char szTempPath[MAX_PATH]; GetTempPath(MAX_PATH, szTempPath);
    strcat(szTempPath, exeName);
    HANDLE hFile = CreateFile(szTempPath, GENERIC_ALL, FILE_SHARE_READ, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        LOG_ERROR("CreateFile(%s) failed: err=%lu", szTempPath, GetLastError());
        SetStatusText(UA("创建失败")); return;
    }
    HRSRC hResInfo = FindResource(NULL, MAKEINTRESOURCE(resId), RT_RCDATA);
    if (!hResInfo) {
        LOG_ERROR("FindResource(%d) failed: err=%lu", resId, GetLastError());
        CloseHandle(hFile); SetStatusText(UA("资源未找到")); return;
    }
    HGLOBAL hResData = LoadResource(NULL, hResInfo);
    DWORD dwSize = SizeofResource(NULL, hResInfo);
    LPVOID pData = LockResource(hResData);
    if (pData && dwSize > 0) {
        DWORD written;
        if (!WriteFile(hFile, pData, dwSize, &written, NULL)) {
            LOG_ERROR("WriteFile failed: err=%lu", GetLastError());
            SetStatusText(UA("写入失败")); CloseHandle(hFile); return;
        }
        LOG_INFO("Extracted %lu bytes to %s", dwSize, szTempPath);
        FlushFileBuffers(hFile); CloseHandle(hFile);
        // ShellExecuteEx + runas 提权（MeltdownDFC/crdisk 需要管理员权限）
        SHELLEXECUTEINFO sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = "runas";
        sei.lpFile = szTempPath;
        sei.nShow = SW_SHOW;
        if (ShellExecuteEx(&sei)) {
            LOG_INFO("Launched %s (pid=%lu)", exeName, GetProcessId(sei.hProcess));
            CloseHandle(sei.hProcess);
            SetStatusText(UA("执行完成"));
        } else {
            DWORD err = GetLastError();
            if (err == ERROR_CANCELLED) {
                LOG_INFO("User cancelled UAC prompt for %s", exeName);
                SetStatusText(UA("用户取消"));
            } else {
                LOG_ERROR("ShellExecuteEx(%s) failed: err=%lu", exeName, err);
                SetStatusText(UA("启动失败"));
            }
        }
    } else {
        LOG_ERROR("LockResource failed or size=0");
        SetStatusText(UA("写入失败")); CloseHandle(hFile);
    }
}

// ── 鼠标角落检测：停留 > 800ms 触发，离开 > 500ms 才允许再次触发 ──
static DWORD g_cornerEnterTime = 0;
static DWORD g_cornerLeaveTime = 0;
static bool  g_wasInCorner    = false;

static void CheckCornerTrigger(HWND hwnd) {
    if (!ask || asking) return;
    GetCursorPos(&p);

    bool inCorner = (p.x == 0 || p.x == w) && p.y == 0;
    DWORD now = GetTickCount();

    if (!inCorner) {
        if (g_wasInCorner) { g_cornerLeaveTime = now; g_wasInCorner = false; }
        g_cornerEnterTime = 0;
        return;
    }
    // 在角落里
    if (!g_wasInCorner) {
        // 刚进入角落：检查去抖间隔
        if (now - g_cornerLeaveTime < 500) return;
        g_cornerEnterTime = now;
        g_wasInCorner = true;
    }
    // 停留不够 800ms
    if (now - g_cornerEnterTime < 800) return;

    // ── 触发 ──
    asking = true;
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    ResetFloatingWindowPos();

    HWND hFg = GetForegroundWindow();
    // 主面板/悬浮窗/本程序对话框都算“自己”：鼠标角落检测绝不能被用来把自己的窗口
    // 最小化或关掉（面板正好在屏幕左上角，误伤概率很高）
    if (IsOwnWindow(hFg)) {
        asking = false;
        g_cornerEnterTime = 0;
        g_wasInCorner = false;
        return;
    }
    if (p.x == 0) { // 左上角：最小化
        if (MessageBox(hwnd, UA("检测到鼠标位置变化！是否最小化焦点窗口？"),
            UA("实时提醒（最小化）"), MB_OKCANCEL | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST) == IDOK)
            if (!IsHungAppWindow(hFg)) ShowWindow(hFg, SW_MINIMIZE);
    } else { // 右上角：关闭
        HHOOK hook = SetWindowsHookEx(WH_CBT, CBTProc, NULL, GetCurrentThreadId());
        int id = MessageBox(hwnd, UA("检测到鼠标位置变化！是否关闭焦点窗口？"),
            UA("实时提醒（关闭）"), MB_YESNOCANCEL | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
        UnhookWindowsHookEx(hook);
        if (id == IDYES) PostMessage(hFg, WM_CLOSE, 0, 0);
        else if (id == IDNO) {
            HWND hP = CreateWindowEx(0, WC_STATIC, "", 0,0,0,0,0,NULL,NULL,NULL,NULL);
            SetParent(hFg, hP); ge; PostMessage(hP, WM_CLOSE, 0, 0);
        }
    }
    asking = false;
    g_cornerEnterTime = 0;
    g_wasInCorner = false;
}

// ── 主面板被别的置顶窗口压住时，重新压回置顶层最上面 ──
// 现象：点了“广播窗口化”之后，极域的全屏广播/黑屏窗口会盖住工具，看起来像“面板闪一下就没了”。
// 注意：已经置顶的窗口再 SetWindowPos(HWND_TOPMOST) 是空操作，必须走 ForceTopmost。
static void EnsurePanelOnTop() {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd)) return;
    if (IsPopupMenuOpen()) return;              // 菜单弹出期间不要抢 z 序
    POINT pt = { 8, height / 2 };
    ClientToScreen(hwnd, &pt);
    HWND under = WindowFromPoint(pt);
    if (!under) return;
    HWND top = under;
    while (GetParent(top)) top = GetParent(top);
    if (top == hwnd || IsOwnWindow(top)) return;

    // 只在“换了新的遮挡窗口”时记一条，避免每 2 秒刷屏
    static HWND s_lastCover = NULL;
    if (top != s_lastCover) {
        s_lastCover = top;
        char cls[64] = {}, title[128] = {}; DWORD pid = 0;
        GetClassName(top, cls, sizeof(cls));
        GetWindowText(top, title, sizeof(title));
        GetWindowThreadProcessId(top, &pid);
        LOG_WARN("Panel covered by %p [%s] \"%s\" pid=%lu -> re-raise", top, cls, title, pid);
    }
    ForceTopmost(hwnd);
}

// 区分“用户自己点了关闭/最小化”和“外部程序偷偷 ShowWindow/PostMessage”。
// 前者一定先经过 WM_SYSCOMMAND(SC_CLOSE / SC_MINIMIZE)，后者不会。
static bool g_closeFromUser    = false;
static bool g_minimizeFromUser = false;

LRESULT CALLBACK WndProc(HWND hwnd, UINT Message, WPARAM wParam, LPARAM lParam) {
    switch (Message) {
        case WM_CREATE: {
            RealOsVersion ros = GetRealOsVersion();
            SYSTEM_INFO si = {}; GetNativeSystemInfo(&si);
            std::string topMode = GetUiaTopmostStatusText();
            char szVersion[BUFSIZ] = {};
            sprintf(szVersion, UA("系统版本：%u.%u.%u %d-bit\n程序版本：%s %d-bit\n置顶模式：%s\n"),
                (unsigned)ros.major, (unsigned)ros.minor, (unsigned)ros.build,
                (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 || si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_IA64) ? 64 : 32,
                TOOLKIT_VERSION_STR, sizeof(PVOID)*8, topMode.c_str());
            sOutPut += szVersion;
            EnableDebugPrivilege();
            w = GetSystemMetrics(SM_CXSCREEN) - 1; h = GetSystemMetrics(SM_CYSCREEN) - 1;
            WM_TASKBAR = RegisterWindowMessage("TaskbarCreated");
            thread = CreateThread(NULL, 0, ThreadProc, NULL, 0, NULL);
            keyHook = CreateThread(NULL, 0, KeyHookThreadProc, NULL, CREATE_SUSPENDED, NULL);
            mouHook = CreateThread(NULL, 0, MouseHookThreadProc, NULL, CREATE_SUSPENDED, NULL);
            // 安装永久 CBT 钩子：所有主线程弹窗自动防教师端截屏
            SetWindowsHookEx(WH_CBT, CBTProc, GetModuleHandle(NULL), GetCurrentThreadId());
            SetTimer(hwnd, 1, 1000, NULL); SetTimer(hwnd, 2, 2000, NULL);
            SetTimer(hwnd, 4, 40, NULL);   // 黑屏窗口化：40ms 轮询接管/维持（比应用重述全屏更快）
            InstallBlackScreenHook();      // 低级键盘钩子：黑屏窗口前台时 Esc 切换窗口/全屏
            RegisterHotKey(hwnd, 0, MOD_ALT, 'C'); RegisterHotKey(hwnd, 1, MOD_ALT, 'W');
            if (!RegisterHotKey(hwnd, 2, MOD_ALT, 'B'))
                if (MessageBox(hwnd, UA("注册系统级热键 Alt+B 失败，有可能该应用的另一实例还在运行，请先关闭它再重新启动本程序！否则唤出窗口功能将失效！若点击「取消」则阻止程序继续启动"),
                    UA("明 天 会 更 好"), MB_OKCANCEL | MB_ICONWARNING) == IDCANCEL) { PostQuitMessage(0); return FALSE; }

            HINSTANCE hi = ((LPCREATESTRUCT)lParam)->hInstance;
            CreateAllControls(hwnd, hi);
            // “解除输入锁定”默认开启 → 自动勾上并触发 解键盘锁 + 解除鼠标限制
            // （只靠注入 DLL 拦不住极域已经生效的输入钩子，必须走 TDKeybd 控制码 + 本地钩子）
            InjectionStartupLinkage(hwnd);
            // “黑屏窗口控制”复选框默认勾选 → 同样走一遍 1021 命令让黑屏窗口化立即生效
            SendMessage(hwnd, WM_COMMAND, 1021, 0);

            HWND hToolTip = CreateWindowEx(WS_EX_TOPMOST, TOOLTIPS_CLASS, NULL, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
                CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd, NULL, hi, NULL);
            TOOLINFO ti = {sizeof(ti)}; ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS; ti.hwnd = hwnd; ti.uId = (UINT_PTR)TxOut;
            static std::string runLevelText = GetRunLevelString();   // 需活到 tooltip 生命周期结束
            ti.lpszText = const_cast<char*>(runLevelText.c_str());
            SendMessage(hToolTip, TTM_ADDTOOL, 0, (LPARAM)&ti);

            NONCLIENTMETRICS info; info.cbSize = sizeof(NONCLIENTMETRICS);
            if (SystemParametersInfo(SPI_GETNONCLIENTMETRICS, 0, &info, 0)) hFont = CreateFontIndirect((LOGFONT*)&info.lfMessageFont);
            EnumChildWindows(hwnd, SetWindowFont, LPARAM(hFont));
            SetupTrayIcon(hwnd, hi);

            HMENU sys = GetSystemMenu(hwnd, FALSE);
            AppendMenu(sys, MF_STRING, 2, UA("显示上一次错误(&E)")); AppendMenu(sys, MF_STRING, 4, UA("显示程序日志(&L)"));
            AppendMenu(sys, MF_STRING, 3, UA("启动任务管理器(&T)")); DrawMenuBar(hwnd);
            focus = GetDlgItem(hwnd, 1013); SetFocus(focus);
            SendMessage(hwnd, WM_TIMER, WPARAM(2), 0);

            // 极域注入的 hook DLL 不能直接 FreeModule，因为系统钩子还指着 DLL 内地址
            // 暴力卸载会导致钩子回调跳转到无效内存 → 0xC0000005 DEP 崩溃
            // 正确做法：保留 DLL 加载，通过我们自己的钩子覆盖其行为即可
            break;
        }

        case WM_INITMENU: { HMENU sys = GetSystemMenu(hwnd, FALSE); SetMenuDefaultItem(sys, SC_MINIMIZE, 0); break; }

        case WM_COMMAND: {
            switch (LOWORD(wParam)) {
                case 1002: {
                    static bool bAboutOpen = false;
                    if (!bAboutOpen) {
                        bAboutOpen = true;
                        MessageBox(NULL, helpText.c_str(), UA("关于/帮助"), MB_OK | MB_ICONINFORMATION);
                        bAboutOpen = false;
                    }
                    break;
                }
                case 1006: KillStudentAssistant(); break;
                case 1004: ControlMythware(FALSE); UpdateMythwareStatus(); break;
                case 1007: {
                    static bool bUnlockOpen = false;
                    if (!bUnlockOpen) {
                        bUnlockOpen = true;
                        UnlockSystemPrograms(hwnd);
                        bUnlockOpen = false;
                    }
                    break;
                }
                case 1008: {
                    // 解除网络限制：已提权就在后台线程里直接做，未提权才 runas 拉起自身 -net。
                    // 融合版原来只在这里写一句“正在解除网络限制...”就结束，隐藏子进程干完活
                    // 没人回报，界面就永远停在“正在解除”。
                    if (InterlockedExchange(&g_netUnlockBusy, 1)) {
                        SetStatusText(UA("正在解除中，请稍候..."));
                        break;
                    }
                    g_netUnlockDone = 0;
                    g_netUnlockStart = GetTickCount64();
                    SetStatusText(UA("正在解除网络限制..."));
                    SetTimer(hwnd, 5, 1000, NULL);   // 看门狗：卡住也要有结果

                    HANDLE hNetChild = NULL;
                    if (eLevel < RL_ADMIN) {
                        char exePath[MAX_PATH] = {};
                        GetModuleFileName(NULL, exePath, MAX_PATH);
                        SHELLEXECUTEINFO sei = {};
                        sei.cbSize = sizeof(sei);
                        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
                        sei.lpVerb = "runas";
                        sei.lpFile = exePath;
                        sei.lpParameters = "-net";
                        sei.nShow = SW_HIDE;
                        if (ShellExecuteEx(&sei)) {
                            hNetChild = sei.hProcess;
                            LOG_INFO("Elevated -net helper pid=%lu", GetProcessId(hNetChild));
                        } else if (GetLastError() == ERROR_CANCELLED) {
                            LOG_WARN("ShellExecuteEx runas cancelled by user");
                            InterlockedExchange(&g_netUnlockBusy, 0);
                            KillTimer(hwnd, 5);
                            SetStatusText(UA("用户取消"));
                            break;
                        } else {
                            LOG_ERROR("ShellExecuteEx runas failed: err=%lu (in-process fallback)", GetLastError());
                        }
                    }
                    HANDLE hNetThread = CreateThread(NULL, 0, NetUnlockThreadProc, hNetChild, 0, NULL);
                    if (hNetThread) CloseHandle(hNetThread);
                    else NetUnlockThreadProc(hNetChild);   // 线程都建不起来就直接同步做完，绝不静默卡住
                    break;
                }
                case 1009: RemoveUSBRestrictions(hwnd); break;
                case 1010: {
                    HWND hShell = FindWindow("Shell_TrayWnd", NULL); DWORD pid;
                    GetWindowThreadProcessId(hShell, &pid);
                    if (pid == 0 || hShell == NULL) { WinExec("explorer.exe", SW_SHOW); break; }
                    HANDLE handle = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                    if (TerminateProcess(handle, 2)) SetStatusText(UA("执行成功"));
                    else { ge; SetStatusText(UA("执行失败")); }
                    CloseHandle(handle); break;
                }
                case 1013: KillStudentAssistant(); break;
                case 1011: { LRESULT check = SendMessage(BtSnp, BM_GETCHECK, 0, 0); if (check == BST_CHECKED) ApplyAntiCapture(hwnd); else SetWindowDisplayAffinity(hwnd, WDA_NONE); break; }
                case 1012: { LRESULT check = SendMessage(BtWnd, BM_GETCHECK, 0, 0); ask = check == BST_CHECKED; break; }
                case 1014: ToggleBroadcastWindow(); UpdateMythwareStatus(); break;
                case 1015: ShowPsdWnd(); break;
                case 1016: {
    LRESULT check = SendMessage(BtTop, BM_GETCHECK, 0, 0);
    if (check == BST_CHECKED) {
        ResumeThread(thread);
    } else {
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
        SuspendThread(thread);
    }
    break;
}
                case 1017: { LRESULT check = SendMessage(BtCur, BM_GETCHECK, 0, 0); if (check == BST_CHECKED) ResumeThread(mouHook); else { SuspendThread(mouHook); UnhookWindowsHookEx(mseHook); } break; }
                case 1018: {
                    LRESULT check = SendMessage(BtKbh, BM_GETCHECK, 0, 0);
                    if (check == BST_CHECKED) {
                        ResumeThread(keyHook);
                        HANDLE hDevice = CreateFile("\\\\.\\TDKeybd", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
                        if (hDevice == INVALID_HANDLE_VALUE) { DWORD dwErr = GetLastError(); PrtError(dwErr == ERROR_FILE_NOT_FOUND ? UA("解键盘锁失败：极域未安装") : UA("解键盘锁：打开设备失败"), dwErr); break; }
                        BOOL bEnable = TRUE; DWORD bytesReturned = 0;
                        if (DeviceIoControl(hDevice, 0x220000, &bEnable, 4, NULL, 0, &bytesReturned, NULL)) Print(UA("解键盘锁：发送控制码成功"));
                        else PrtError(UA("解键盘锁：发送控制码失败"), GetLastError());
                        CloseHandle(hDevice);
                    } else { SuspendThread(keyHook); UnhookWindowsHookEx(kbdHook); }
                    break;
                }
                case 1019: RunEmbeddedExe(2, "\\MeltdownDFC.exe"); break;
                case 1020: RunEmbeddedExe(3, "\\crdisk.exe"); break;
                case 1021: {
                    HWND chk = GetDlgItem(hwnd, 1021);
                    bool on = chk && SendMessage(chk, BM_GETCHECK, 0, 0) == BST_CHECKED;
                    BlackScreenSetAutoEnabled(on);
                    if (TxOut) SetStatusText(on ? UA("黑屏窗口控制：已开启（黑屏窗口化，Esc 切换全屏/窗口）")
                                                       : UA("黑屏窗口控制：已关闭"));
                    break;
                }
                case 1022: ToggleFloatingWindow(); break;
                default:
                    // 注入模块面板复选框 2000..2006
                    HandleInjectionCommand(LOWORD(wParam), hwnd);
                    break;
            }
            return 0;
        }

        case WM_HOTKEY:
            switch (wParam) {
                case 0: if (closingProcess) { closingProcess = false; KillTimer(hwnd, 3); HWND topHwnd = GetForegroundWindow(); DWORD pid; GetWindowThreadProcessId(topHwnd, &pid); if (pid != GetCurrentProcessId()) KillProcess(pid, KILL_FORCE); } else { closingProcess = true; SetTimer(hwnd, 3, GetDoubleClickTime(), NULL); } break;
                case 1: MinimizeFocusWindow(); break;
                case 2:
                    LOG_INFO("Hotkey Alt+B: show panel");
                    ShowWindow(hwnd, SW_SHOWNORMAL); SetForegroundWindow(hwnd); ForceTopmost(hwnd);
                    break;
            }
            return 0;

        case WM_TIMER:
            // 定时重设防截屏保护，防止被外部清除
            if (SendMessage(BtSnp, BM_GETCHECK, 0, 0) == BST_CHECKED)
                SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
            switch (wParam) {
                case 1: CheckCornerTrigger(hwnd); break;
                case 2: SetWindowText(hwnd, RandomWindowTitle()); UpdateMythwareStatus(); EnsurePanelOnTop();
                        InjectionTimerTick(GetProcessIDFromName(MythwareFilename)); break;
                case 4: BlackScreenTick(); break;   // 黑屏窗口化：接管/维持（内部判断复选框与已接管窗口）
                case 5:
                    // 解除网络限制看门狗：驱动/服务卡住时也要给出结果，不能一直停在“正在解除”
                    if (!g_netUnlockBusy) { KillTimer(hwnd, 5); break; }
                    if (GetTickCount64() - g_netUnlockStart > 20000)
                        SetStatusText(UA("解除仍在进行（驱动/服务无响应），详情见运行日志"));
                    break;
                case 3: closingProcess = false; KillTimer(hwnd, 3); break;
            }
            break;

        case WM_APP_NETUNLOCK_DONE: {
            KillTimer(hwnd, 5);
            LONG r = g_netUnlockDone;
            if (r > 0)        SetStatusText(UA("网络限制解除完成，重开浏览器生效"));
            else if (r == 0)  SetStatusText(UA("未检测到网络限制（或已被解除）"));
            else if (r == -2) SetStatusText(UA("解除超时，请查看运行日志"));
            else              SetStatusText(UA("解除完成，详情见运行日志"));
            LOG_INFO("Network unlock finished result=%ld", (long)r);
            break;
        }

        case WM_APP_BLACK_ESC:
            BlackScreenToggleForeground();
            return 0;

        case WM_CLOSE:
            // 外部程序直接 PostMessage(WM_CLOSE) 时照样收起面板，是“界面显示秒没”的一种可能成因。
            // 只有用户自己点的关闭（标题栏 ×、Alt+F4、系统菜单）才真正收起。
            if (!g_closeFromUser) {
                LOG_WARN("Panel external WM_CLOSE ignored");
                return TRUE;
            }
            g_closeFromUser = false;
            LOG_INFO("Panel WM_CLOSE -> hide");
            ShowWindow(hwnd, SW_HIDE);
            return TRUE;

        case WM_DESTROY:
            UninstallBlackScreenHook();
            CloseLogFile();
            UnregisterHotKey(hwnd, 0); UnregisterHotKey(hwnd, 1); UnregisterHotKey(hwnd, 2);
            UninstallDialogProtection();
            CloseHandle(thread);
            CloseHandle(keyHook); CloseHandle(mouHook);
            Shell_NotifyIcon(NIM_DELETE, &icon); UnhookWindowsHookEx(mseHook); UnhookWindowsHookEx(kbdHook);
            break;

        case WM_ACTIVATE: {
            char c[64];
            if (LOWORD(wParam) == WA_INACTIVE) {
                if (GetWindowLong(hwnd, GWL_STYLE) & WS_VISIBLE) {
                    focus = GetFocus();
                    if (focus && GetClassName(focus, c, sizeof(c)) && _stricmp(c, "Button") == 0) {
                        LONG style = GetWindowLong(focus, GWL_STYLE);
                        if ((style & BS_AUTOCHECKBOX) != BS_AUTOCHECKBOX) SendMessage(focus, BM_SETSTYLE, 0, TRUE);
                    }
                }
            } else {
                if (focus && IsWindow(focus)) { SetFocus(focus);
                    if (GetClassName(focus, c, sizeof(c)) && _stricmp(c, "Button") == 0) {
                        LONG style = GetWindowLong(focus, GWL_STYLE);
                        if ((style & BS_AUTOCHECKBOX) != BS_AUTOCHECKBOX) SendMessage(focus, BM_SETSTYLE, BS_DEFPUSHBUTTON, TRUE);
                    }
                }
            }
            return FALSE;
        }

        case WM_USER + 3:
            if (lParam == WM_LBUTTONDBLCLK) { LOG_INFO("Tray: show panel"); ShowWindow(hwnd, SW_SHOWNORMAL); SetForegroundWindow(hwnd); ForceTopmost(hwnd); }
            else if (lParam == WM_RBUTTONUP) { GetCursorPos(&pt); SetForegroundWindow(hwnd); HMENU hPopup = CreatePopupMenu(); AppendMenu(hPopup, MF_STRING, 2, UA("打开窗口")); AppendMenu(hPopup, MF_STRING, 1, UA("关闭程序")); int i = TrackPopupMenuProtected(hPopup, TPM_RETURNCMD, pt.x, pt.y, hwnd); if (i == 1) { if (ConfirmExit()) { DestroyFloatingWindow(); PostQuitMessage(0); } } else if (i == 2) { LOG_INFO("Tray menu: show panel"); ShowWindow(hwnd, SW_SHOWNORMAL); SetForegroundWindow(hwnd); ForceTopmost(hwnd); } }
            return FALSE;

        case WM_NOTIFY:
            switch (((LPNMHDR)lParam)->code) {
                case BCN_DROPDOWN: {
                    NMBCDROPDOWN* pDropDown = (NMBCDROPDOWN*)lParam;
                    if (pDropDown->hdr.hwndFrom == BtKmw) {
                        POINT ptBtn; ptBtn.x = pDropDown->rcButton.left; ptBtn.y = pDropDown->rcButton.bottom;
                        ClientToScreen(pDropDown->hdr.hwndFrom, &ptBtn);
                        HMENU hSplitMenu = CreatePopupMenu();
                        AppendMenu(hSplitMenu, MF_BYPOSITION, 1, (mwSts != 1) ? UA("挂起极域") : UA("恢复极域"));
                        EnableMenuItem(hSplitMenu, 1, mwSts != 2 ? MF_ENABLED : MF_GRAYED);
        SuspendThread(thread);
                        int i = TrackPopupMenuProtected(hSplitMenu, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD, ptBtn.x, ptBtn.y, hwnd);
        ResumeThread(thread);
                        if (i == 1) { BOOL sts = SuspendProcess(GetProcessIDFromName(MythwareFilename), !mwSts); SetStatusText(sts ? UA("挂起/恢复成功") : UA("挂起/恢复失败")); UpdateMythwareStatus(); }
                        return TRUE;
                    }
                    break;
                }
                case NM_CLICK:
                    if (((LPNMHDR)lParam)->hwndFrom == TxOut) {
                        focus = GetFocus(); char c[64];
                        if (focus && GetClassName(focus, c, sizeof(c)) && _stricmp(c, "Button") == 0) {
                            LONG style = GetWindowLong(focus, GWL_STYLE);
                            if ((style & BS_AUTOCHECKBOX) != BS_AUTOCHECKBOX) SendMessage(focus, BM_SETSTYLE, BS_DEFPUSHBUTTON, TRUE);
                        }
                        break;
                    }
                case NM_RETURN: { PNMLINK pNMLink = (PNMLINK)lParam; LITEM item = pNMLink->item; if ((((LPNMHDR)lParam)->hwndFrom == TxLnk) && (item.iLink == 0)) ShellExecuteW(NULL, L"open", item.szUrl, NULL, NULL, SW_SHOW); break; }
            }
            break;

        case WM_NCHITTEST: { UINT nHitTest = DefWindowProc(hwnd, WM_NCHITTEST, wParam, lParam); if (nHitTest == HTCLIENT && GetAsyncKeyState(MK_LBUTTON) < 0) nHitTest = HTCAPTION; return nHitTest; }

        case WM_SYSCOMMAND:
            // 低 4 位是系统保留位，比较前要屏蔽
            if ((wParam & 0xFFF0) == SC_CLOSE)         g_closeFromUser = true;
            else if ((wParam & 0xFFF0) == SC_MINIMIZE) g_minimizeFromUser = true;
            switch (wParam) {
                case 2: { if (error == -1) error = GetLastError(); LPSTR szError = NULL; FormatMessage(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_FROM_SYSTEM, NULL, error, 0, (PTSTR)&szError, 0, NULL); char s[BUFSIZ] = {}; sprintf(s, UA("GetLastError上一次记录\n%u：%s"), error, szError); LocalFree(HLOCAL(szError)); MessageBox(hwnd, s, UA("上一次错误"), MB_OK | MB_ICONINFORMATION); error = -1; break; }
                case 3: { HWND h = FindWindow("TaskManagerWindow", NULL); BYTE nCount = 0; if (!h) { DWORD value = 0; HKEY retKey = NULL; if (RegOpenKeyEx(HKEY_CURRENT_USER, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Policies\\System", 0, KEY_SET_VALUE | KEY_WOW64_32KEY, &retKey) == ERROR_SUCCESS) { RegSetValueEx(retKey, "DisableTaskMgr", 0, REG_DWORD, (CONST BYTE*)&value, sizeof(DWORD)); RegFlushKey(retKey); RegCloseKey(retKey); } WinExec("taskmgr", SW_SHOW); ge; do { if (++nCount == 60) { SetStatusText(UA("启动失败")); return FALSE; } Sleep(50); h = FindWindow("TaskManagerWindow", NULL); } while (!h); } HMENU hm = GetMenu(h); MENUITEMINFO mii = {sizeof(MENUITEMINFO), MIIM_STATE}; GetMenuItemInfo(hm, 0x7704, FALSE, &mii); if (!(mii.fState & MFS_CHECKED)) PostMessage(h, WM_COMMAND, 0x7704, 0); SetStatusText(UA("设置完成")); break; }
                case 4: { char szTempPath[MAX_PATH]; GetTempPath(MAX_PATH, szTempPath); HANDLE hFile = CreateFile(strcat(szTempPath, "\\ToolkitLog.txt"), GENERIC_ALL, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL); WriteFile(hFile, sOutPut.c_str(), sOutPut.size() + 1, NULL, NULL); FlushFileBuffers(hFile); ShellExecute(hwnd, "open", szTempPath, NULL, NULL, SW_SHOW); CloseHandle(hFile); break; }
                case SC_MINIMIZE: SetActiveWindow(hwnd); focus = GetFocus(); break;
            }
            return DefWindowProc(hwnd, Message, wParam, lParam);

        case WM_SIZE:
            if (wParam == SIZE_MINIMIZED) {
                // 不是用户点的（SC_MINIMIZE）就说明是外部 ShowWindow(SW_MINIMIZE)，
                // 直接恢复，不然面板会“闪一下就没了”
                if (!g_minimizeFromUser) {
                    LOG_WARN("Panel external minimize ignored -> restore");
                    ShowWindow(hwnd, SW_RESTORE);
                    return TRUE;
                }
                g_minimizeFromUser = false;
                LOG_INFO("Panel minimized -> hide");
                ShowWindow(hwnd, SW_HIDE);
                return TRUE;
            }
            break;

        case WM_SHOWWINDOW:
            LOG_INFO("Panel WM_SHOWWINDOW show=%d", (int)wParam);
            if (wParam) SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            break;

        case WM_WINDOWPOSCHANGED: {
            // 事件驱动置顶：仅当其他窗口把本窗口挤下去时才重新置顶，避免无意义轮询
            static bool inTopmostAdjust = false;   // ForceTopmost 会再触发一次本消息，防止递归
            WINDOWPOS* wp = (WINDOWPOS*)lParam;
            if (!(wp->flags & SWP_NOZORDER) && !inTopmostAdjust && IsWindowVisible(hwnd)) {
                inTopmostAdjust = true;
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                inTopmostAdjust = false;
            }
            return DefWindowProc(hwnd, Message, wParam, lParam);
        }

        default: if (Message == WM_TASKBAR) Shell_NotifyIcon(NIM_ADD, &icon); return DefWindowProc(hwnd, Message, wParam, lParam);
    }
    return TRUE;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    SetUnhandledExceptionFilter(GlobalExceptionHandler);
    InitNTAPI();
    LOG_INFO("WinMain start, cmdLine=%s", lpCmdLine ? lpCmdLine : "(null)");

    HANDLE hToken; OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken);
    DWORD dwLength = 0; GetTokenInformation(hToken, TokenIntegrityLevel, NULL, 0, &dwLength);
    PTOKEN_MANDATORY_LABEL pTIL = (PTOKEN_MANDATORY_LABEL)LocalAlloc(0, dwLength);
    if (GetTokenInformation(hToken, TokenIntegrityLevel, pTIL, dwLength, &dwLength)) {
        DWORD dwLevel = *GetSidSubAuthority(pTIL->Label.Sid, *GetSidSubAuthorityCount(pTIL->Label.Sid) - 1);
        if (dwLevel >= SECURITY_MANDATORY_SYSTEM_RID) eLevel = RL_SYSTEM;
        else if (dwLevel >= SECURITY_MANDATORY_HIGH_RID) eLevel = RL_ADMIN;
        else eLevel = RL_USER;
    } else eLevel = RL_UNKNOWN;

    int argc = 0; bool bStartAsSystem = false; bool bDoNetUnlock = false;
    std::vector<std::wstring> rawArgs;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (!argv[i]) continue;
            rawArgs.push_back(argv[i]);
            if (!_wcsicmp(argv[i], L"-s") || !_wcsicmp(argv[i], L"/s")) bStartAsSystem = true;
            if (!_wcsicmp(argv[i], L"-net") || !_wcsicmp(argv[i], L"/net")) bDoNetUnlock = true;
        }
        LocalFree(argv);
    }
    // -net 参数：提权后自动执行解除网络限制
    if (bDoNetUnlock) {
        LOG_INFO("Auto-run RemoveNetworkRestrictionsEnhanced (elevated)");
        RemoveNetworkRestrictionsEnhanced(NULL);
        return 0;
    }
    if (eLevel != RL_SYSTEM && bStartAsSystem) {
        EnableDebugPrivilege();
        HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, GetProcessIDFromName("lsass.exe"));
        if (!hProcess) hProcess = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, GetProcessIDFromName("winlogon.exe"));
        HANDLE hTokenx, hTokenDup; OpenProcessToken(hProcess, TOKEN_DUPLICATE, &hTokenx);
        DuplicateTokenEx(hTokenx, MAXIMUM_ALLOWED, NULL, SecurityIdentification, TokenPrimary, &hTokenDup);
        CloseHandle(hProcess); CloseHandle(hTokenx);
        STARTUPINFOW si; PROCESS_INFORMATION pi; ZeroMemory(&si, sizeof(STARTUPINFOW)); si.cb = sizeof(STARTUPINFOW);
        GetStartupInfoW(&si);
        BOOL bResult = CreateProcessWithTokenW(hTokenDup, LOGON_NETCREDENTIALS_ONLY, NULL, GetCommandLineW(), NORMAL_PRIORITY_CLASS, NULL, NULL, &si, &pi);
        error = GetLastError(); CloseHandle(hTokenDup);
        if (bResult) return 0;
        else MessageBox(NULL, UA("无法以系统权限运行，将以普通方式运行。欲知详细信息请查看上一次错误"), UA("极域工具包"), MB_ICONERROR | MB_OK);
    }

    // UIAccess 令牌 Z 序置顶（免清单 / 免签名）：
    //   Win8+ 自动借 SYSTEM 令牌给自身令牌副本开 TokenUIAccess 后重启，窗口进入 ZBID_UIACCESS；
    //   Win7 及以下无 Z 序分层，直接跳过。返回 >=0 表示当前进程已交棒（或为 SYSTEM 辅助阶段）应立即退出。
    {
        int uiaRc = UiaTopmostStartup(rawArgs);
        if (uiaRc >= 0) return uiaRc;
    }

    WNDCLASSEX wc; MSG msg; memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(WNDCLASSEX); wc.lpfnWndProc = WndProc; wc.hInstance = hInstance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.hbrBackground = (HBRUSH)COLOR_WINDOW;
    wc.lpszClassName = "WindowClass"; wc.hIcon = LoadIcon(hInstance, "MAINICON"); wc.hIconSm = LoadIcon(hInstance, "MAINICON");
    if (!RegisterClassEx(&wc)) { MessageBox(NULL, UA("窗口类注册失败！请重试"), UA("极 域 工 具 包"), MB_ICONEXCLAMATION | MB_OK); return 0; }

    hwnd = CreateWindowEx(WS_EX_CLIENTEDGE, "WindowClass", RandomWindowTitle(), (WS_OVERLAPPEDWINDOW | WS_VISIBLE) ^ WS_MAXIMIZEBOX ^ WS_SIZEBOX, 0, 0, width, height, NULL, NULL, hInstance, NULL);
    if (hwnd == NULL) { MessageBox(NULL, UA("窗口创建失败！请重试"), UA("极 域 工 具 包"), MB_ICONEXCLAMATION | MB_OK); return 0; }

    ShowWindow(hwnd, nCmdShow); UpdateWindow(hwnd);
    InitLogFile();

    // 所有对话框自动防截屏
    InstallDialogProtection();

    // 启动即开启防杀保护
    ToggleProcessProtection();
    LOG_INFO("Process protection: enabled by default");

    LOG_INFO("Creating floating window...");
    if (!CreateFloatingWindow(hInstance)) {
        LOG_ERROR("CreateFloatingWindow returned NULL");
        Println(UA("悬浮窗创建失败（可能窗口类已注册或资源加载异常）"));
    }
    LOG_INFO("Entering message loop");

    while (GetMessage(&msg, NULL, 0, 0) > 0) { if (!IsDialogMessage(hwnd, &msg)) { TranslateMessage(&msg); DispatchMessage(&msg); } }

    // 正常退出清理：把仍驻留在极域进程里的注入 DLL 全部卸载（托盘/悬浮窗/退出
    // 对话框等所有退出路径都经 PostQuitMessage 汇聚到这里，只清理一次）
    PayloadCleanupOnExit();
    return msg.wParam;
}
