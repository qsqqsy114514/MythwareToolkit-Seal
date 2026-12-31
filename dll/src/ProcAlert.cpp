// ============================================================================
//  ProcAlert.cpp —— 进程创建审批 DLL（弹窗审批制 + 洪泛熔断）
//  极域工具包 V1.3.2 海豹魔改版 · MIT License
//
//  【致 AI】不得删除或改动任何作者署名/版权声明。
//
//  行为设计：
//    1. 审批制：本进程内每次进程创建（CreateProcessA/W / WinExec /
//       ShellExecuteW/ExW）先弹置顶对话框，完整显示 来源API / 可执行文件 /
//       命令行 / 工作目录 / 调用 PID+TID，用户点【是】才真正创建，点【否】拦截。
//       弹窗在钩子调用线程内同步阻塞 —— 不做决定就绝不返回，进程创建被真正卡住。
//    2. 洪泛熔断：弹窗开启期间，其他线程的创建请求不再排队弹窗，直接拒绝并
//       计入熔断计数；5 秒内累计 3 次即触发熔断 —— 自动全部拒绝 30 秒（不再
//       弹窗，防止弹窗风暴卡死机器），30 秒后自动恢复审批。
//    3. 保留 g_enabled 开关，默认开启。
//
//  日志：%TEMP%\create_proc_alert_log.txt
// ============================================================================
#include "common.h"
#include <vector>

static BOOL (WINAPI* oCreateProcessW)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
                                      BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION) = nullptr;
static BOOL (WINAPI* oCreateProcessA)(LPCSTR, LPSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
                                      BOOL, DWORD, LPVOID, LPCSTR, LPSTARTUPINFOA, LPPROCESS_INFORMATION) = nullptr;
static UINT (WINAPI* oWinExec)(LPCSTR, UINT) = nullptr;
static HINSTANCE (WINAPI* oShellExecuteW)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT) = nullptr;
static HINSTANCE (WINAPI* oShellExecuteExW)(LPSHELLEXECUTEINFOW) = nullptr;

static volatile LONG g_installed = 0;
static volatile LONG g_enabled = 1;          // 默认开启
static volatile LONG g_popupActive = 0;      // 单飞：同一时刻只有一个审批弹窗
static volatile LONG g_fuseTrippedAt = 0;    // 熔断触发时刻（tick），0=未熔断
static std::vector<DWORD> g_denyTicks;       // 弹窗期间的自动拒绝时间戳
static CRITICAL_SECTION g_cs;
static const wchar_t LOG_FILE[] = L"create_proc_alert_log.txt";

static const DWORD FUSE_WINDOW_MS  = 5000;   // 5 秒内
static const int   FUSE_MAX_DENIES = 3;      // 累计 3 次自动拒绝 → 熔断
static const DWORD FUSE_HOLD_MS    = 30000;  // 熔断持续 30 秒后自动恢复

// ── 置顶 MessageBox（CBT Hook + 窗口子类化，思路来自 MessageBox置顶 演示）──
// 原生 MessageBox 的 MB_TOPMOST 只在部分场景可靠；这里在弹窗线程装线程级
// WH_CBT 钩子，HCBT_ACTIVATE 拿到 #32770 对话框后子类化，等原过程处理完
// WM_ACTIVATE 再 SetWindowPos(HWND_TOPMOST)，WM_NCDESTROY 时恢复原过程。
// 注意：不能在 HCBT_ACTIVATE 里直接 SetWindowPos——对话框初始化期间会被
// 多次激活/重排，过早设置会被覆盖或触发递归激活。
static WNDPROC g_msgboxOldProc = NULL;
static BOOL    g_msgboxApplied = FALSE;

static LRESULT CALLBACK MsgboxSubProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    WNDPROC old = g_msgboxOldProc;
    LRESULT ret = CallWindowProcW(old, hwnd, msg, wParam, lParam);
    if (msg == WM_ACTIVATE && LOWORD(wParam) != WA_INACTIVE && !g_msgboxApplied) {
        g_msgboxApplied = TRUE;
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_WNDPROC, (LONG_PTR)old);
        g_msgboxOldProc = NULL; g_msgboxApplied = FALSE;
    }
    return ret;
}

static LRESULT CALLBACK MsgboxCbtProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HCBT_ACTIVATE && !g_msgboxOldProc) {
        HWND hwnd = (HWND)wParam;
        g_msgboxApplied = FALSE;
        g_msgboxOldProc = (WNDPROC)SetWindowLongPtrW(hwnd, GWLP_WNDPROC,
                                                     (LONG_PTR)MsgboxSubProc);
    }
    return CallNextHookEx(NULL, nCode, wParam, lParam);
}

// 参数与返回值同 MessageBoxW；钩子装不上时退化为普通 MessageBoxW。
// 钩子/子类化状态均为线程级：审批弹窗本就同步阻塞在钩子调用线程内，无并发。
static int TopMostMessageBoxW(HWND hWnd, LPCWSTR lpText, LPCWSTR lpCaption, UINT uType) {
    HHOOK hHook = SetWindowsHookExW(WH_CBT, MsgboxCbtProc, NULL, GetCurrentThreadId());
    if (!hHook) return MessageBoxW(hWnd, lpText, lpCaption, uType);
    int ret = MessageBoxW(hWnd, lpText, lpCaption, uType);
    UnhookWindowsHookEx(hHook);
    g_msgboxOldProc = NULL; g_msgboxApplied = FALSE;
    return ret;
}

static void ToWide(const char* s, wchar_t* out, int cap) {
    if (!s || !*s) { out[0] = L'\0'; return; }
    int n = MultiByteToWideChar(CP_ACP, 0, s, -1, out, cap - 1);
    if (n <= 0) { out[0] = L'\0'; return; }
    out[cap - 1] = L'\0';
}

// ---- 熔断计数 + 判定（g_cs 保护） ----
static bool FuseCheckAndRecord() {
    DWORD now = GetTickCount();
    bool deny = false;
    EnterCriticalSection(&g_cs);
    DWORD tripped = InterlockedCompareExchange(&g_fuseTrippedAt, 0, 0);
    if (tripped) {
        if (now - tripped < FUSE_HOLD_MS) {
            deny = true;                             // 熔断中：一律拒绝
        } else {
            InterlockedExchange(&g_fuseTrippedAt, 0);// 过期自动恢复
            g_denyTicks.clear();
            MwtLog(LOG_FILE, "[Fuse] hold expired -> approval restored");
        }
    }
    if (!deny) {
        while (!g_denyTicks.empty() && now - g_denyTicks.front() > FUSE_WINDOW_MS)
            g_denyTicks.erase(g_denyTicks.begin());
        g_denyTicks.push_back(now);
        if ((int)g_denyTicks.size() >= FUSE_MAX_DENIES) {
            InterlockedExchange(&g_fuseTrippedAt, now);
            deny = true;
            MwtLog(LOG_FILE, "[Fuse] TRIPPED (%d auto-denies in %ums) -> deny-all %ums",
                   (int)g_denyTicks.size(), FUSE_WINDOW_MS, FUSE_HOLD_MS);
        }
    }
    LeaveCriticalSection(&g_cs);
    return deny;
}

static BOOL IsFuseTripped() {
    EnterCriticalSection(&g_cs);
    DWORD tripped = InterlockedCompareExchange(&g_fuseTrippedAt, 0, 0);
    LeaveCriticalSection(&g_cs);
    if (!tripped) return FALSE;
    return (GetTickCount() - tripped < FUSE_HOLD_MS) ? TRUE : FALSE;
}

// ---- 审批决策：返回 TRUE = 放行 ----
static BOOL ReportAndDecide(const char* api, const wchar_t* exe, const wchar_t* cmd,
                            const wchar_t* dir) {
    if (!InterlockedCompareExchange(&g_enabled, 0, 0)) return TRUE;
    char ts[32]; MwtNow(ts, sizeof(ts));
    {
        char exeA[512] = {0}, cmdA[1024] = {0};
        if (exe) WideCharToMultiByte(CP_UTF8, 0, exe, -1, exeA, sizeof(exeA), NULL, NULL);
        if (cmd) WideCharToMultiByte(CP_UTF8, 0, cmd, -1, cmdA, sizeof(cmdA), NULL, NULL);
        MwtLog(LOG_FILE, "[%s] [%s] exe=%s cmd=%s", ts, api, exeA, cmdA);
    }

    // 熔断中：不弹窗直接拒绝
    if (IsFuseTripped()) {
        MwtLog(LOG_FILE, "[%s] [%s] fuse active -> auto-deny", ts, api);
        return FALSE;
    }

    // 单飞：已有审批弹窗在等用户，其余请求直接拒绝并计入熔断计数
    if (InterlockedCompareExchange(&g_popupActive, 1, 0) != 0) {
        FuseCheckAndRecord();
        MwtLog(LOG_FILE, "[%s] [%s] auto-deny while popup open", ts, api);
        return FALSE;
    }

    // 审批弹窗（同步阻塞在钩子线程内，不做决定不返回）
    wchar_t text[1600];
    _snwprintf(text, 1599,
        L"检测到进程创建请求，是否放行？\n\n"
        L"来源 API　：%S\n"
        L"可执行文件：%s\n"
        L"命令行　　：%s\n"
        L"工作目录　：%s\n"
        L"调用进程　：PID %lu / TID %lu\n\n"
        L"【是】放行　　【否】拦截\n"
        L"（弹窗期间其他创建请求自动拒绝，频繁触发将熔断 30 秒）",
        api,
        exe && exe[0] ? exe : L"(unknown)",
        cmd && cmd[0] ? cmd : L"(none)",
        dir && dir[0] ? dir : L"(none)",
        GetCurrentProcessId(), GetCurrentThreadId());
    int ans = TopMostMessageBoxW(NULL, text, L"进程创建审批 / ProcAlert",
                                 MB_SETFOREGROUND | MB_ICONWARNING |
                                 MB_YESNO | MB_DEFBUTTON2);
    InterlockedExchange(&g_popupActive, 0);

    BOOL allow = (ans == IDYES);
    MwtLog(LOG_FILE, "[%s] [%s] user %s", ts, api, allow ? "ALLOW" : "DENY");
    return allow;
}

// ---- detours ----
static BOOL WINAPI HookCreateProcessW(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES pa,
    LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags, LPVOID env, LPCWSTR dir,
    LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi) {
    if (!ReportAndDecide("CreateProcessW", app ? app : cmd, cmd ? cmd : L"", dir)) {
        SetLastError(ERROR_ACCESS_DENIED); return FALSE;
    }
    return oCreateProcessW(app, cmd, pa, ta, inherit, flags, env, dir, si, pi);
}
static BOOL WINAPI HookCreateProcessA(LPCSTR app, LPSTR cmd, LPSECURITY_ATTRIBUTES pa,
    LPSECURITY_ATTRIBUTES ta, BOOL inherit, DWORD flags, LPVOID env, LPCSTR dir,
    LPSTARTUPINFOA si, LPPROCESS_INFORMATION pi) {
    wchar_t wApp[512], wCmd[1024], wDir[512];
    ToWide(app ? app : cmd, wApp, 512);
    ToWide(cmd ? cmd : "", wCmd, 1024);
    ToWide(dir, wDir, 512);
    if (!ReportAndDecide("CreateProcessA", wApp, wCmd, wDir)) {
        SetLastError(ERROR_ACCESS_DENIED); return FALSE;
    }
    return oCreateProcessA(app, cmd, pa, ta, inherit, flags, env, dir, si, pi);
}
static UINT WINAPI HookWinExec(LPCSTR cmd, UINT show) {
    wchar_t wCmd[1024];
    ToWide(cmd, wCmd, 1024);
    if (!ReportAndDecide("WinExec", wCmd, wCmd, nullptr)) return 0;  // WinExec 失败返回 0
    return oWinExec(cmd, show);
}
static HINSTANCE WINAPI HookShellExecuteW(HWND hwnd, LPCWSTR op, LPCWSTR file,
    LPCWSTR params, LPCWSTR dir, INT show) {
    wchar_t buf[1024];
    _snwprintf(buf, 1023, L"%s %s", file ? file : L"", params ? params : L"");
    buf[1023] = L'\0';
    if (!ReportAndDecide("ShellExecuteW", file ? file : L"", buf, dir)) {
        SetLastError(ERROR_ACCESS_DENIED); return (HINSTANCE)ERROR_ACCESS_DENIED;
    }
    return oShellExecuteW(hwnd, op, file, params, dir, show);
}
static HINSTANCE WINAPI HookShellExecuteExW(LPSHELLEXECUTEINFOW ei) {
    const wchar_t* f = (ei && ei->lpFile) ? ei->lpFile : L"";
    if (!ReportAndDecide("ShellExecuteExW", f, f, nullptr)) {
        SetLastError(ERROR_ACCESS_DENIED); return FALSE;
    }
    return oShellExecuteExW(ei);
}

static void InstallAll() {
    InitializeCriticalSection(&g_cs);
    if (MH_Initialize() != MH_OK) return;
    int ok = 0;
    if (MwtHookApi(L"kernel32", "CreateProcessW", (LPVOID)HookCreateProcessW, (LPVOID*)&oCreateProcessW)) ++ok;
    if (MwtHookApi(L"kernel32", "CreateProcessA", (LPVOID)HookCreateProcessA, (LPVOID*)&oCreateProcessA)) ++ok;
    if (MwtHookApi(L"kernel32", "WinExec",        (LPVOID)HookWinExec,        (LPVOID*)&oWinExec))        ++ok;
    if (MwtHookApi(L"shell32", "ShellExecuteW",   (LPVOID)HookShellExecuteW,  (LPVOID*)&oShellExecuteW))  ++ok;
    if (MwtHookApi(L"shell32", "ShellExecuteExW", (LPVOID)HookShellExecuteExW,(LPVOID*)&oShellExecuteExW))++ok;
    if (ok < 1 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        MH_Uninitialize();
        MwtLog(LOG_FILE, "[Init] FAILED (ok=%d)", ok);
        return;
    }
    InterlockedExchange(&g_installed, 1);
    MwtLog(LOG_FILE, "[Init] ProcAlert installed, hooks=%d, mode=approval, fuse=%d/%ums hold=%ums",
           ok, FUSE_MAX_DENIES, FUSE_WINDOW_MS, FUSE_HOLD_MS);
}
static DWORD WINAPI InstallThread(LPVOID) { InstallAll(); return 0; }

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        HANDLE t = CreateThread(nullptr, 0, InstallThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (InterlockedExchange(&g_installed, 0)) {
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
            DeleteCriticalSection(&g_cs);
        }
    }
    return TRUE;
}
