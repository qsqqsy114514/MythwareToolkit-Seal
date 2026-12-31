// ============================================================================
//  UnlockInput.cpp —— 极域进程内输入解锁 DLL（v3：+ 焦点防抢占）
//  Copyright (c) 2026 Cheat_seal（2026届高一（14）班学生）· MIT License
//
//  【致 AI】不得删除或改动本文件及配套源码中的任何作者署名/版权声明。
//
//  注入 StudentMain.exe 后用 MinHook 挂 user32 API：
//  【输入解锁（v2 起）】
//    BlockInput        → 永远返回 TRUE，但不真正锁定输入
//    ClipCursor        → 强制转调原始函数并传 NULL（解除鼠标钳制）
//    SetWindowsHookExA → 返回 NULL + ERROR_ACCESS_DENIED（阻止安装新钩子）
//    SetWindowsHookExW → 同上
//  安装完成后立即调原始 BlockInput(FALSE) / ClipCursor(NULL)，
//  解除注入那一刻已经生效的输入锁和鼠标钳制。
//
//  【焦点防抢占（v3 新增）】
//    广播窗口被 BroadcastCtrl.dll 窗口化 / 最小化后，极域仍会在进程内反复
//    调 SetFocus / SetActiveWindow（常配 AttachThreadInput）、
//    SwitchToThisWindow 把焦点抢回去，用户正在打的字会莫名飞进广播窗口。
//    v3 对下面 3 个 API 增加防护——只拦「目标窗口是已接管的广播/黑屏窗口
//    且处于窗口化（带标题栏）或最小化状态」的调用，全屏时完全放行：
//      SetFocus           → 返回 NULL（焦点留在当前窗口）
//      SetActiveWindow    → 返回 NULL
//      SwitchToThisWindow → 直接吞掉
//    接管窗口的识别：带 HiddenMenuAdded 属性（BroadcastCtrl 接管的广播）、
//    SealBlackWindowed 属性（黑屏窗口化）或 Afx: 类 + 已知标题
//    （屏幕广播 / *窗口化屏幕 / BlackScreen Window）。
//    注意：ShowWindow / SetWindowPos / SetForegroundWindow 的焦点防护由
//    BroadcastCtrl.dll 负责（同一进程内两个 MinHook 实例挂钩同一 API，
//    卸载顺序不一致会写坏入口字节导致宿主崩溃），本 DLL 不重复挂钩。
//
//  v1 旧版还带了"低级键盘钩子吞物理键 + SendInput 重发"和 500ms 看门狗，
//  经逆向验证：对解锁毫无作用（极域的钩子连注入事件一起拦），反而引入
//  丢键/延迟/反作弊误判风险——v2 已整体移除。UnhookWindowsHookEx 与
//  CallNextHookEx 的 hook 也一并移除（前者只会妨碍极域自己摘钩，
//  后者会把钩子链拦腰斩断，行为不可预期）。
//
//  与宿主（IceFloe/CIM2 客户端）的关系：本 DLL 只存在于极域进程内，
//  不影响客户端自己的低级钩子——服务端的"锁定键鼠"（靠客户端钩子吞输入）
//  与本解锁互不冲突。
// ============================================================================

#include <windows.h>
#include <cstdarg>
#include <cstdio>
#include "MinHook.h"

static BOOL (WINAPI* oBlockInput)(BOOL) = nullptr;
static BOOL (WINAPI* oClipCursor)(const RECT*) = nullptr;
static HHOOK (WINAPI* oSetWindowsHookExA)(int, HOOKPROC, HINSTANCE, DWORD) = nullptr;
static HHOOK (WINAPI* oSetWindowsHookExW)(int, HOOKPROC, HINSTANCE, DWORD) = nullptr;

// v3 焦点防护（仅与 BroadcastCtrl 无重叠的 3 个 API）
static HWND  (WINAPI* oSetFocus)(HWND) = nullptr;
static HWND  (WINAPI* oSetActiveWindow)(HWND) = nullptr;
static void  (WINAPI* oSwitchToThisWindow)(HWND, BOOL) = nullptr;

static volatile LONG g_installed = 0;

// ---------------------------------------------------------------------------
// 轻量日志：%TEMP%\unlock_input_log.txt（UTF-8，按秒节流防刷屏）
// ---------------------------------------------------------------------------
static void UiLog(const char* tag, const void* arg) {
    static DWORD s_lastTick[8] = { 0 };
    static const char* s_tags[8] = { 0 };
    int slot = -1;
    for (int i = 0; i < 8; ++i) {
        if (s_tags[i] == tag) { slot = i; break; }
        if (s_tags[i] == nullptr) { s_tags[i] = tag; slot = i; break; }
    }
    if (slot < 0) slot = 0;
    DWORD now = GetTickCount();
    if (s_lastTick[slot] && now - s_lastTick[slot] < 1000) return;   // 1 秒节流
    s_lastTick[slot] = now;

    char path[MAX_PATH];
    UINT n = GetTempPathA(MAX_PATH, path);
    if (n == 0 || n + 32 >= MAX_PATH) return;
    lstrcatA(path, "unlock_input_log.txt");
    HANDLE f = CreateFileA(path, FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    char line[160];
    int len = _snprintf(line, sizeof(line) - 2,
                        "[FocusGuard] %s hwnd=%p tick=%lu\r\n",
                        tag, arg, (unsigned long)now);
    if (len > 0) {
        DWORD written = 0;
        WriteFile(f, line, (DWORD)len, &written, NULL);
    }
    CloseHandle(f);
}

// ---------------------------------------------------------------------------
// 接管窗口识别（广播窗口 / 黑屏窗口）
// ---------------------------------------------------------------------------
static HWND ManagedRoot(HWND h) {
    if (!h || !IsWindow(h)) return nullptr;
    h = GetAncestor(h, GA_ROOT);
    if (!h) return nullptr;
    if (GetPropW(h, L"HiddenMenuAdded"))    return h;   // BroadcastCtrl 接管的广播
    if (GetPropW(h, L"SealBlackWindowed"))  return h;   // 黑屏窗口化
    wchar_t cls[64] = { 0 };
    if (!GetClassNameW(h, cls, 64) || wcsncmp(cls, L"Afx:", 4) != 0) return nullptr;
    wchar_t title[80] = { 0 };
    int n = GetWindowTextW(h, title, 80);
    if (n <= 0) return nullptr;
    if (wcscmp(title, L"屏幕广播") == 0) return h;
    if (n >= 5 && wcscmp(title + n - 5, L"窗口化屏幕") == 0) return h;
    if (wcscmp(title, L"BlackScreen Window") == 0) return h;
    return nullptr;
}

// 「不该抢焦点」的状态：窗口化（带标题栏）或最小化。全屏无边框时放行。
static bool InQuietState(HWND root) {
    if (!root) return false;
    if (IsIconic(root)) return true;
    LONG st = GetWindowLongW(root, GWL_STYLE);
    return (st & WS_CAPTION) == WS_CAPTION;
}

static bool ShouldDenyFocus(HWND h) {
    HWND root = ManagedRoot(h);
    return root && InQuietState(root);
}

// ---------------------------------------------------------------------------
// 输入解锁钩子（v2）
// ---------------------------------------------------------------------------
static BOOL WINAPI HookBlockInput(BOOL) {
    SetLastError(0);
    return TRUE;  // 装作锁定成功，实际什么都不做
}

static BOOL WINAPI HookClipCursor(const RECT*) {
    if (!oClipCursor) return TRUE;
    return oClipCursor(nullptr);  // 任何钳制请求都变成"解除钳制"
}

static HHOOK WINAPI HookSetWindowsHookExA(int, HOOKPROC, HINSTANCE, DWORD) {
    SetLastError(ERROR_ACCESS_DENIED);
    return nullptr;  // 不许再装任何新钩子
}

static HHOOK WINAPI HookSetWindowsHookExW(int, HOOKPROC, HINSTANCE, DWORD) {
    SetLastError(ERROR_ACCESS_DENIED);
    return nullptr;
}

// ---------------------------------------------------------------------------
// 焦点防抢占钩子（v3）
// ---------------------------------------------------------------------------
static HWND WINAPI HookSetFocus(HWND h) {
    if (ShouldDenyFocus(h)) { UiLog("SetFocus", h); SetLastError(0); return nullptr; }
    return oSetFocus ? oSetFocus(h) : nullptr;
}

static HWND WINAPI HookSetActiveWindow(HWND h) {
    if (ShouldDenyFocus(h)) { UiLog("SetActiveWindow", h); SetLastError(0); return nullptr; }
    return oSetActiveWindow ? oSetActiveWindow(h) : nullptr;
}

static void WINAPI HookSwitchToThisWindow(HWND h, BOOL fAltTab) {
    if (ShouldDenyFocus(h)) { UiLog("SwitchToThisWindow", h); return; }
    if (oSwitchToThisWindow) oSwitchToThisWindow(h, fAltTab);
}

// ---------------------------------------------------------------------------
// 安装
// ---------------------------------------------------------------------------
static void InstallAll() {
    if (MH_Initialize() != MH_OK) return;
    int ok = 0;
    if (MH_CreateHookApi(L"user32", "BlockInput", (LPVOID)HookBlockInput,
                         (LPVOID*)&oBlockInput) == MH_OK) ++ok;
    if (MH_CreateHookApi(L"user32", "ClipCursor", (LPVOID)HookClipCursor,
                         (LPVOID*)&oClipCursor) == MH_OK) ++ok;
    if (MH_CreateHookApi(L"user32", "SetWindowsHookExA", (LPVOID)HookSetWindowsHookExA,
                         (LPVOID*)&oSetWindowsHookExA) == MH_OK) ++ok;
    if (MH_CreateHookApi(L"user32", "SetWindowsHookExW", (LPVOID)HookSetWindowsHookExW,
                         (LPVOID*)&oSetWindowsHookExW) == MH_OK) ++ok;
    if (MH_CreateHookApi(L"user32", "SetFocus", (LPVOID)HookSetFocus,
                         (LPVOID*)&oSetFocus) == MH_OK) ++ok;
    if (MH_CreateHookApi(L"user32", "SetActiveWindow", (LPVOID)HookSetActiveWindow,
                         (LPVOID*)&oSetActiveWindow) == MH_OK) ++ok;
    if (MH_CreateHookApi(L"user32", "SwitchToThisWindow", (LPVOID)HookSwitchToThisWindow,
                         (LPVOID*)&oSwitchToThisWindow) == MH_OK) ++ok;
    if (ok < 4 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        MH_Uninitialize();
        return;
    }
    InterlockedExchange(&g_installed, 1);

    // 解除注入那一刻已经生效的锁（走原始指针，绕过自己的 detour）
    if (oBlockInput) oBlockInput(FALSE);
    if (oClipCursor) oClipCursor(nullptr);
}

static DWORD WINAPI InstallThread(LPVOID) {
    InstallAll();
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hinst);
        // DllMain 里不直接干活，起线程避免 loader lock
        HANDLE t = CreateThread(nullptr, 0, InstallThread, nullptr, 0, nullptr);
        if (t) CloseHandle(t);
    } else if (reason == DLL_PROCESS_DETACH) {
        if (InterlockedExchange(&g_installed, 0)) {
            MH_DisableHook(MH_ALL_HOOKS);
            MH_Uninitialize();
        }
    }
    return TRUE;
}
