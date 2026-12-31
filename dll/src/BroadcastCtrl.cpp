// ============================================================================
//  BroadcastCtrl.cpp — 极域工具包 V1.3.2 海豹魔改版 · 广播窗口控制 DLL（v2 重写）
//
//  设计原则（v2）：
//    - 完全不再模拟点击极域广播窗口自带的 1004 控件（也不发 WM_COMMAND 1004），
//      窗口化 / 全屏化 / 画面缩放全部由本 DLL 自己完成；
//    - 所有窗口操作都投递到目标窗口自己的 UI 线程执行（子类化窗口过程），
//      避免跨线程竞态，也让右键系统菜单、WM_SIZE、WM_EXITSIZEMOVE 行为一致；
//    - 画面内容（广播视频子窗口及其后代）按"相对客户区归一化 + 主内容保比例居中"
//      重新布局，全屏 <-> 窗口化 / 用户拖动缩放时内容始终完整可见；
//    - Esc 切换使用本 DLL 安装的 WH_KEYBOARD_LL（独立消息循环线程），
//      焦点在广播窗口或其任意子控件上都能生效；即使极域自己有键盘钩子也不受影响；
//    - 窗口化状态下拦截极域/靶场反复把广播窗口拉回"全屏 + 置顶"以及把内容子窗口
//      重新拉成全屏尺寸的调用，避免来回抖动与显示不全；
//    - 卸载时把广播窗口恢复成接管前的原始样式/位置（恢复全屏），系统菜单项移除。
//
//  右键系统菜单：全屏化 / 窗口化 / 销毁窗口
//  黑屏保护：对带 SealBlackWindowed 属性的黑屏窗口继续拦截 SetWindowPos/SetWindowLong，
//            防止黑屏窗口被应用拉回全屏/置顶（与工具包/客户端的黑屏窗口化配合）。
// ============================================================================
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "MinHook.h"
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>

// ========== 常量 ==========
#define IDM_BC_DESTROY        0xFF00   // 销毁窗口
#define IDM_BC_FULLSCREEN     0xFF01   // 全屏化（全屏 + 置顶，内容铺满）
#define IDM_BC_WINDOWED       0xFF02   // 窗口化（非全屏、非置顶，内容等比居中）

#define MENU_PROP             L"HiddenMenuAdded"     // 与工具包/客户端保持同名，用于黑屏逻辑互斥
#define LOG_FILE_NAME         L"broadcast_ctrl_log.txt"
#define MAX_SUBS              96
#define MAX_LAYOUT            96
#define TOGGLE_MSG_NAME       L"BroadcastCtrl.Toggle"
#define UNLOAD_MSG_NAME       L"BroadcastCtrl.Unload"   // 卸载前同步清理（返回 0x1234）

// 发往目标窗口自身 UI 线程的内部消息（同进程，WM_APP 区间安全）
#define WM_BC_ADOPT           (WM_APP + 0x311)
#define WM_BC_WINDOWIZE       (WM_APP + 0x312)
#define WM_BC_TOGGLE_ESC      (WM_APP + 0x313)
#define WM_BC_UNLOAD          (WM_APP + 0x314)
#define WM_BC_SYNC            (WM_APP + 0x315)   // 状态同步：按窗口真实样式/矩形重算内部状态
#define BC_SYNC_TIMER_ID      0x5140             // 1004 原生切换的延迟补同步定时器

struct LAYOUT_ENTRY {
    HWND  hwnd;
    HWND  parent;
    int   depth;
    float fx, fy, fw, fh;   // 相对顶层客户区的归一化矩形
    int   origW, origH;     // 采集时像素宽高（非主内容按原像素尺寸，不拉伸）
    float aspect;           // 采集时宽高比（主内容等比适配、居中留边）
    BOOL  major;            // 直接子窗口且面积 >= 客户区 35%
};

struct SUBCLASS_ENTRY {
    HWND    hwnd;
    WNDPROC orig;
};

struct CHILD_SNAP {
    HWND h;
    HWND parent;
    RECT rc;
};

struct COLLECT_CTX {
    CHILD_SNAP* arr;
    int*        n;
    POINT       org;
};

static BOOL CALLBACK CollectChildProc(HWND h, LPARAM lp) {
    COLLECT_CTX* c = (COLLECT_CTX*)lp;
    if (*c->n >= MAX_LAYOUT) return FALSE;
    RECT r;
    if (!GetWindowRect(h, &r)) return TRUE;
    CHILD_SNAP& s = c->arr[(*c->n)++];
    s.h = h;
    s.parent = GetParent(h);
    s.rc.left = r.left - c->org.x;
    s.rc.top = r.top - c->org.y;
    s.rc.right = r.right - c->org.x;
    s.rc.bottom = r.bottom - c->org.y;
    return TRUE;
}

// ========== 全局状态 ==========
static HMODULE g_hSelf = NULL;
static CRITICAL_SECTION g_cs;       // 保护子类表 / 布局表 / 菜单状态
static CRITICAL_SECTION g_logCs;    // 保护日志写入
static volatile LONG g_detaching = 0;
static volatile LONG g_hooksInstalled = 0;
static volatile LONG g_running = 0;
static volatile LONG g_savedState = 0;
static volatile LONG g_userFullscreen = 0;  // 1 = 用户主动切到全屏置顶
static volatile LONG g_forceTopmost = 0;    // 1 = 用户在菜单里显式指定过置顶状态
static volatile LONG g_topState = 0;        // 显式指定时的期望置顶值
static volatile LONG g_internalOp = 0;      // >0 表示本 DLL 自己的窗口操作，钩子放行不改写
static volatile LONG g_layoutBusy = 0;
static volatile LONG g_logReady = 0;
static volatile LONG g_postedWindowize = 0;
static volatile LONG g_nativeToggleTick = 0;  // 最近一次 1004 原生切换的 tick，宽限期内防回弹让路

static PVOID g_pvTarget = NULL;
static DWORD g_pid = 0;
static UINT  g_msgToggle = 0;
static UINT  g_msgUnload = 0;
static volatile LONG g_cleaned = 0;     // 1 = 已由 BroadcastCtrl.Unload 完成全部清理

// 原始状态（接管前）/ 目标窗口化状态
static LONG_PTR g_origStyle = 0, g_origExStyle = 0;
static RECT     g_origRect = { 0, 0, 0, 0 };
static LONG_PTR g_winStyle = 0, g_winExStyle = 0;
static RECT     g_winRect = { 0, 0, 0, 0 };
static LONG_PTR g_fullStyle = 0, g_fullExStyle = 0;
static BOOL     g_origWasFullscreen = FALSE;
static BOOL     g_winRectValid = FALSE;
static BOOL     g_menuAdded = FALSE;
static int      g_menuBaseCount = 0;

static SUBCLASS_ENTRY g_subs[MAX_SUBS];
static int g_subCount = 0;
static WNDPROC g_origTargetProc = NULL;

static LAYOUT_ENTRY g_layout[MAX_LAYOUT];
static int g_layoutCount = 0;
static int g_lastClientW = 0, g_lastClientH = 0;

// 线程/事件
static HANDLE g_hStopEvent = NULL;
static HANDLE g_hLoopDone = NULL;
static HANDLE g_hWorkerDone = NULL;
static HANDLE g_hWorkerThread = NULL;
static HANDLE g_hWindowThread = NULL;
static HANDLE g_hKbDone = NULL;
static DWORD  g_kbThreadId = 0;

// ========== 函数指针（MinHook 原始函数） ==========
typedef BOOL (WINAPI *PFN_SetWindowPos)(HWND, HWND, int, int, int, int, UINT);
typedef BOOL (WINAPI *PFN_ShowWindow)(HWND, int);
typedef BOOL (WINAPI *PFN_PostMessageW)(HWND, UINT, WPARAM, LPARAM);
typedef BOOL (WINAPI *PFN_PostMessageA)(HWND, UINT, WPARAM, LPARAM);
typedef LRESULT (WINAPI *PFN_SendMessageW)(HWND, UINT, WPARAM, LPARAM);
typedef LRESULT (WINAPI *PFN_SendMessageA)(HWND, UINT, WPARAM, LPARAM);
typedef BOOL (WINAPI *PFN_SetForegroundWindow)(HWND);
typedef BOOL (WINAPI *PFN_BringWindowToTop)(HWND);
typedef BOOL (WINAPI *PFN_ExitWindowsEx)(UINT, DWORD);
typedef LONG (WINAPI *PFN_ChangeDisplaySettingsW)(DEVMODEW*, DWORD);
typedef LONG (WINAPI *PFN_SetWindowLongW)(HWND, int, LONG);
typedef LONG (WINAPI *PFN_SetWindowLongA)(HWND, int, LONG);

static PFN_SetWindowPos           pSetWindowPos = NULL;
static PFN_ShowWindow             pShowWindow = NULL;
static PFN_PostMessageW           pPostMessageW = NULL;
static PFN_PostMessageA           pPostMessageA = NULL;
static PFN_SendMessageW           pSendMessageW = NULL;
static PFN_SendMessageA           pSendMessageA = NULL;
static PFN_SetForegroundWindow    pSetForegroundWindow = NULL;
static PFN_BringWindowToTop       pBringWindowToTop = NULL;
static PFN_ExitWindowsEx          pExitWindowsEx = NULL;
static PFN_ChangeDisplaySettingsW pChangeDisplaySettingsW = NULL;
static PFN_SetWindowLongW         pSetWindowLongW = NULL;
static PFN_SetWindowLongA         pSetWindowLongA = NULL;

// ========== 日志 ==========
static void BcLog(const wchar_t* fmt, ...) {
    if (InterlockedCompareExchange(&g_logReady, 0, 0) == 0) return;
    wchar_t msg[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(msg, 1023, fmt, ap);
    va_end(ap);
    msg[1023] = L'\0';

    wchar_t temp[MAX_PATH] = { 0 };
    DWORD n = GetTempPathW(MAX_PATH, temp);
    if (n == 0 || n >= MAX_PATH) return;
    wchar_t path[MAX_PATH + 32];
    _snwprintf(path, MAX_PATH + 31, L"%s%s", temp, LOG_FILE_NAME);
    path[MAX_PATH + 31] = L'\0';

    char utf8[2048];
    int len = WideCharToMultiByte(CP_UTF8, 0, msg, -1, utf8, sizeof(utf8) - 1, NULL, NULL);
    if (len <= 1) return;
    len -= 1;

    EnterCriticalSection(&g_logCs);
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, utf8, (DWORD)len, &written, NULL);
        WriteFile(h, "\r\n", 2, &written, NULL);
        CloseHandle(h);
    }
    LeaveCriticalSection(&g_logCs);
}

// ========== 小工具 ==========
static HWND GetTarget(void) {
    return (HWND)InterlockedCompareExchangePointer(&g_pvTarget, NULL, NULL);
}
static void SetTarget(HWND h) {
    InterlockedExchangePointer(&g_pvTarget, (PVOID)h);
}
static bool EndsWith(const wchar_t* s, const wchar_t* suffix) {
    if (!s || !suffix) return false;
    size_t ls = wcslen(s), lf = wcslen(suffix);
    if (lf == 0 || ls < lf) return false;
    return wcscmp(s + ls - lf, suffix) == 0;
}
static DWORD GetWindowProcessId(HWND hWnd) {
    DWORD pid = 0;
    if (hWnd) GetWindowThreadProcessId(hWnd, &pid);
    return pid;
}
static bool IsNearFullscreen(HWND h, int percent) {
    RECT r;
    if (!GetWindowRect(h, &r)) return false;
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    if (sw <= 0 || sh <= 0) return false;
    long long w = (long long)r.right - r.left;
    long long hh = (long long)r.bottom - r.top;
    return w >= (long long)sw * percent / 100 && hh >= (long long)sh * percent / 100;
}
static int WindowDepth(HWND h, HWND stopAt) {
    int d = 0;
    HWND p = GetParent(h);
    while (p && p != stopAt && d < 32) { ++d; p = GetParent(p); }
    return d;
}
static bool IsDescendantOf(HWND h, HWND ancestor) {
    if (!h || !ancestor) return false;
    if (h == ancestor) return true;
    HWND p = GetParent(h);
    int guard = 0;
    while (p && guard++ < 64) {
        if (p == ancestor) return true;
        p = GetParent(p);
    }
    return false;
}

// ========== 子类化表 ==========
static WNDPROC FindOrig(HWND hWnd) {
    WNDPROC ret = NULL;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_subCount; ++i) {
        if (g_subs[i].hwnd == hWnd) { ret = g_subs[i].orig; break; }
    }
    LeaveCriticalSection(&g_cs);
    return ret;
}

static LRESULT CALLBACK TargetWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam);

static void SubclassOne(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_subCount; ++i) {
        if (g_subs[i].hwnd == hWnd) { LeaveCriticalSection(&g_cs); return; }
    }
    if (g_subCount < MAX_SUBS) {
        WNDPROC cur = (WNDPROC)GetWindowLongPtrW(hWnd, GWLP_WNDPROC);
        if (cur && cur != TargetWndProc) {
            if (hWnd == GetTarget()) g_origTargetProc = cur;
            g_subs[g_subCount].hwnd = hWnd;
            g_subs[g_subCount].orig = cur;
            ++g_subCount;
            SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)TargetWndProc);
        } else if (cur == TargetWndProc) {
            // 已经是我们的窗口过程（理论上不会发生），补记原始过程避免丢链
        }
    }
    LeaveCriticalSection(&g_cs);
}

static BOOL CALLBACK EnumSubclassChildProc(HWND h, LPARAM) {
    SubclassOne(h);
    return TRUE;
}

static void SubclassTree(HWND top) {
    if (!top) return;
    SubclassOne(top);
    EnumChildWindows(top, EnumSubclassChildProc, 0);
}

static void RemoveSubEntry(HWND hWnd) {
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_subCount; ++i) {
        if (g_subs[i].hwnd == hWnd) {
            g_subs[i] = g_subs[--g_subCount];
            break;
        }
    }
    LeaveCriticalSection(&g_cs);
}

// ========== 布局：归一化快照 + 等比缩放 ==========
// 采集所有后代窗口相对顶层客户区的归一化矩形。主内容窗口（直接子窗口且面积 >= 35%）
// 保比例居中适配；其余控件（按钮/工具条等）保持像素尺寸，只按比例移动位置。
static void SyncLayoutChildren(HWND top) {
    RECT cr;
    if (!GetClientRect(top, &cr)) return;
    int cw = cr.right > 0 ? cr.right : 1;
    int ch = cr.bottom > 0 ? cr.bottom : 1;

    POINT topClient = { 0, 0 };
    ClientToScreen(top, &topClient);

    // 先收集当前所有后代
    static CHILD_SNAP snaps[MAX_LAYOUT];
    int snapCount = 0;
    COLLECT_CTX ctx;
    ctx.arr = snaps;
    ctx.n = &snapCount;
    ctx.org = topClient;
    EnumChildWindows(top, CollectChildProc, (LPARAM)&ctx);

    EnterCriticalSection(&g_cs);
    for (int k = 0; k < snapCount; ++k) {
        HWND h = snaps[k].h;
        bool exists = false;
        for (int i = 0; i < g_layoutCount; ++i) {
            if (g_layout[i].hwnd == h) { exists = true; break; }
        }
        if (exists || g_layoutCount >= MAX_LAYOUT) continue;
        LAYOUT_ENTRY& e = g_layout[g_layoutCount];
        e.hwnd = h;
        e.parent = snaps[k].parent;
        e.depth = WindowDepth(h, top);
        int w = snaps[k].rc.right - snaps[k].rc.left;
        int hh = snaps[k].rc.bottom - snaps[k].rc.top;
        if (w < 1) w = 1;
        if (hh < 1) hh = 1;
        e.fx = (float)snaps[k].rc.left / (float)cw;
        e.fy = (float)snaps[k].rc.top / (float)ch;
        e.fw = (float)w / (float)cw;
        e.fh = (float)hh / (float)ch;
        e.origW = w;
        e.origH = hh;
        e.aspect = (float)w / (float)hh;
        double area = (double)w * (double)hh;
        double clientArea = (double)cw * (double)ch;
        e.major = (snaps[k].parent == top && area >= clientArea * 0.35) ? TRUE : FALSE;
        ++g_layoutCount;
    }
    // 按深度升序（父窗口先算）
    for (int i = 1; i < g_layoutCount; ++i) {
        LAYOUT_ENTRY tmp = g_layout[i];
        int j = i - 1;
        while (j >= 0 && g_layout[j].depth > tmp.depth) {
            g_layout[j + 1] = g_layout[j];
            --j;
        }
        g_layout[j + 1] = tmp;
    }
    LeaveCriticalSection(&g_cs);
}

static void SnapshotLayout(HWND top) {
    EnterCriticalSection(&g_cs);
    g_layoutCount = 0;
    RECT cr;
    if (GetClientRect(top, &cr)) {
        g_lastClientW = cr.right;
        g_lastClientH = cr.bottom;
    }
    LeaveCriticalSection(&g_cs);
    SyncLayoutChildren(top);
}

// 根据归一化布局计算每个后代在"顶层客户区坐标系"里的目标矩形
static void ComputeLayoutRects(const LAYOUT_ENTRY* ents, int n, int cw, int ch, RECT* out) {
    for (int i = 0; i < n; ++i) {
        const LAYOUT_ENTRY& e = ents[i];
        int x, y, w, h;
        if (e.major) {
            float bx = e.fx * cw, by = e.fy * ch, bw = e.fw * cw, bh = e.fh * ch;
            if (bw < 1.0f) bw = 1.0f;
            if (bh < 1.0f) bh = 1.0f;
            if (e.aspect > 0.01f) {
                if (bw / bh > e.aspect) {
                    h = (int)(bh + 0.5f);
                    w = (int)(h * e.aspect + 0.5f);
                } else {
                    w = (int)(bw + 0.5f);
                    h = (int)(w / e.aspect + 0.5f);
                }
            } else {
                w = (int)(bw + 0.5f);
                h = (int)(bh + 0.5f);
            }
            if (w < 1) w = 1;
            if (h < 1) h = 1;
            x = (int)(bx + (bw - w) / 2.0f + 0.5f);
            y = (int)(by + (bh - h) / 2.0f + 0.5f);
        } else {
            w = e.origW;
            h = e.origH;
            if (w < 1) w = 1;
            if (h < 1) h = 1;
            x = (int)(e.fx * cw + 0.5f);
            y = (int)(e.fy * ch + 0.5f);
            if (e.parent == GetTarget()) {
                if (w > cw) w = cw > 0 ? cw : 1;
                if (h > ch) h = ch > 0 ? ch : 1;
                if (x > cw - w) x = cw - w;
                if (y > ch - h) y = ch - h;
                if (x < 0) x = 0;
                if (y < 0) y = 0;
            }
        }
        out[i].left = x;
        out[i].top = y;
        out[i].right = x + w;
        out[i].bottom = y + h;
    }
}

// 把后代窗口重新摆到目标布局（只动位置/大小，不动 Z 序）
static void EnforceLayout(HWND top, bool allowLog) {
    if (!top || !IsWindow(top)) return;
    if (InterlockedIncrement(&g_layoutBusy) > 1) {
        InterlockedDecrement(&g_layoutBusy);
        return;
    }
    SyncLayoutChildren(top);

    LAYOUT_ENTRY ents[MAX_LAYOUT];
    int n = 0;
    EnterCriticalSection(&g_cs);
    n = g_layoutCount;
    for (int i = 0; i < n; ++i) ents[i] = g_layout[i];
    LeaveCriticalSection(&g_cs);

    RECT cr;
    if (!GetClientRect(top, &cr)) { InterlockedDecrement(&g_layoutBusy); return; }
    int cw = cr.right, ch = cr.bottom;
    if (cw <= 0 || ch <= 0) { InterlockedDecrement(&g_layoutBusy); return; }

    RECT out[MAX_LAYOUT];
    ComputeLayoutRects(ents, n, cw, ch, out);

    POINT topOrg = { 0, 0 };
    ClientToScreen(top, &topOrg);
    int moved = 0;
    for (int i = 0; i < n; ++i) {
        HWND h = ents[i].hwnd;
        if (!h || !IsWindow(h)) continue;
        HWND parent = ents[i].parent;
        if (!parent || !IsWindow(parent)) continue;
        POINT pOrg = { 0, 0 };
        ClientToScreen(parent, &pOrg);
        int w = out[i].right - out[i].left;
        int hh = out[i].bottom - out[i].top;
        int x = out[i].left - (pOrg.x - topOrg.x);
        int y = out[i].top - (pOrg.y - topOrg.y);
        RECT cur;
        if (!GetWindowRect(h, &cur)) continue;
        int expSx = pOrg.x + x, expSy = pOrg.y + y;
        if (cur.left == expSx && cur.top == expSy &&
            (cur.right - cur.left) == w && (cur.bottom - cur.top) == hh) {
            continue;
        }
        if (pSetWindowPos)
            pSetWindowPos(h, NULL, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
        else
            SetWindowPos(h, NULL, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageTimeoutW(h, WM_SIZE, SIZE_RESTORED, MAKELPARAM(w, hh),
                            SMTO_ABORTIFHUNG, 30, NULL);
        ++moved;
    }
    g_lastClientW = cw;
    g_lastClientH = ch;
    if (allowLog && moved > 0) {
        BcLog(L"[Layout] client=%dx%d children=%d moved=%d", cw, ch, n, moved);
    }
    InterlockedDecrement(&g_layoutBusy);
}

// 在窗口化状态下计算某个后代窗口的期望位置（父客户区坐标），供钩子拦截应用重排
static bool ExpectedChildRect(HWND child, RECT* outParentClient) {
    LAYOUT_ENTRY ents[MAX_LAYOUT];
    int n = 0;
    HWND top = GetTarget();
    if (!top || !IsWindow(top)) return false;
    EnterCriticalSection(&g_cs);
    n = g_layoutCount;
    for (int i = 0; i < n; ++i) ents[i] = g_layout[i];
    LeaveCriticalSection(&g_cs);
    if (n == 0) return false;
    int idx = -1;
    for (int i = 0; i < n; ++i) {
        if (ents[i].hwnd == child) { idx = i; break; }
    }
    if (idx < 0) return false;

    RECT cr;
    if (!GetClientRect(top, &cr)) return false;
    int cw = cr.right, ch = cr.bottom;
    if (cw <= 0 || ch <= 0) return false;
    RECT out[MAX_LAYOUT];
    ComputeLayoutRects(ents, n, cw, ch, out);

    POINT topOrg = { 0, 0 };
    ClientToScreen(top, &topOrg);
    HWND parent = ents[idx].parent;
    if (!parent || !IsWindow(parent)) return false;
    POINT pOrg = { 0, 0 };
    ClientToScreen(parent, &pOrg);
    outParentClient->left = out[idx].left - (pOrg.x - topOrg.x);
    outParentClient->top = out[idx].top - (pOrg.y - topOrg.y);
    outParentClient->right = outParentClient->left + (out[idx].right - out[idx].left);
    outParentClient->bottom = outParentClient->top + (out[idx].bottom - out[idx].top);
    return true;
}

// ========== 系统菜单 ==========
static void RemoveBroadcastMenu(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return;
    if (!g_menuAdded) return;
    HMENU hMenu = GetSystemMenu(hWnd, FALSE);
    if (hMenu) {
        int cnt = GetMenuItemCount(hMenu);
        while (cnt > g_menuBaseCount) {
            if (!DeleteMenu(hMenu, cnt - 1, MF_BYPOSITION)) break;
            --cnt;
        }
        DrawMenuBar(hWnd);
    }
    RemovePropW(hWnd, MENU_PROP);
    g_menuAdded = FALSE;
}

static void AddBroadcastMenu(HWND hWnd) {
    if (!hWnd || !IsWindow(hWnd)) return;
    if (GetPropW(hWnd, MENU_PROP) != NULL) return;
    HMENU hMenu = GetSystemMenu(hWnd, FALSE);
    if (!hMenu) {
        LONG_PTR style = GetWindowLongPtrW(hWnd, GWL_STYLE);
        SetWindowLongPtrW(hWnd, GWL_STYLE, style | WS_SYSMENU);
        hMenu = GetSystemMenu(hWnd, FALSE);
    }
    if (!hMenu) {
        BcLog(L"[Menu] GetSystemMenu failed hwnd=%p err=%lu", hWnd, GetLastError());
        return;
    }
    g_menuBaseCount = GetMenuItemCount(hMenu);
    if (g_menuBaseCount < 0) g_menuBaseCount = 0;
    // 只保留三个动作：全屏化 / 窗口化 / 销毁窗口（不再把置顶与全屏拆成独立项）
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, IDM_BC_FULLSCREEN, L"全屏化");
    AppendMenuW(hMenu, MF_STRING, IDM_BC_WINDOWED, L"窗口化");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, IDM_BC_DESTROY, L"销毁窗口");
    DrawMenuBar(hWnd);
    SetPropW(hWnd, MENU_PROP, (HANDLE)1);
    g_menuAdded = TRUE;
    BcLog(L"[Menu] 已挂载系统菜单 hwnd=%p baseCount=%d", hWnd, g_menuBaseCount);
}

// ========== 窗口化 / 全屏化 / 置顶 ==========
static bool WantTopMost(void) {
    LONG uf = InterlockedCompareExchange(&g_userFullscreen, 0, 0);
    LONG ft = InterlockedCompareExchange(&g_forceTopmost, 0, 0);
    LONG ts = InterlockedCompareExchange(&g_topState, 0, 0);
    return ((uf || ft) ? (ts != 0) : false);
}

static void RememberWindowedRect(HWND h) {
    if (!h || !IsWindow(h)) return;
    if (InterlockedCompareExchange(&g_userFullscreen, 0, 0) != 0) return;
    if (IsIconic(h) || !IsWindowVisible(h)) return;
    RECT r;
    if (!GetWindowRect(h, &r)) return;
    if (r.right - r.left < 200 || r.bottom - r.top < 150) return;
    g_winRect = r;
    g_winRectValid = TRUE;
}

static void ApplyWindowed(HWND h, bool resetPos) {
    if (!h || !IsWindow(h)) return;
    InterlockedIncrement(&g_internalOp);
    InterlockedExchange(&g_userFullscreen, 0);
    InterlockedExchange(&g_forceTopmost, 0);
    InterlockedExchange(&g_topState, 0);

    if (IsIconic(h)) {
        if (pShowWindow) pShowWindow(h, SW_RESTORE);
        else ShowWindow(h, SW_RESTORE);
    }

    RECT rc = g_winRect;
    if (resetPos || !g_winRectValid || rc.right - rc.left < 200 || rc.bottom - rc.top < 150) {
        RECT wa = { 0, 0, 0, 0 };
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        int aw = wa.right - wa.left, ah = wa.bottom - wa.top;
        if (aw <= 0) aw = GetSystemMetrics(SM_CXSCREEN);
        if (ah <= 0) ah = GetSystemMetrics(SM_CYSCREEN);
        int w = aw - 120; if (w > 1280) w = 1280; if (w < 480) w = aw;
        int hh = ah - 120; if (hh > 800) hh = 800; if (hh < 360) hh = ah;
        rc.left = wa.left + (aw - w) / 2;
        rc.top = wa.top + (ah - hh) / 2;
        rc.right = rc.left + w;
        rc.bottom = rc.top + hh;
    }

    SetWindowLongPtrW(h, GWL_STYLE, g_winStyle);
    SetWindowLongPtrW(h, GWL_EXSTYLE, g_winExStyle);
    if (pSetWindowPos)
        pSetWindowPos(h, HWND_NOTOPMOST, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                      SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    else
        SetWindowPos(h, HWND_NOTOPMOST, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);

    g_winRect = rc;
    g_winRectValid = TRUE;
    EnforceLayout(h, true);
    InterlockedDecrement(&g_internalOp);
    BcLog(L"[Windowed] 已窗口化并取消置顶 hwnd=%p rect=(%ld,%ld)-(%ld,%ld) style=0x%08X",
          h, rc.left, rc.top, rc.right, rc.bottom, (unsigned)g_winStyle);
}

static void ApplyFullscreen(HWND h) {
    if (!h || !IsWindow(h)) return;
    InterlockedIncrement(&g_internalOp);
    // 记住用户当前的窗口化位置，下次取消全屏回到这里
    if (InterlockedCompareExchange(&g_userFullscreen, 0, 0) == 0 && !IsIconic(h)) {
        RECT cur;
        if (GetWindowRect(h, &cur) && cur.right - cur.left >= 200 && cur.bottom - cur.top >= 150) {
            g_winRect = cur;
            g_winRectValid = TRUE;
        }
    }
    InterlockedExchange(&g_userFullscreen, 1);
    InterlockedExchange(&g_forceTopmost, 1);
    InterlockedExchange(&g_topState, 1);

    if (IsIconic(h)) {
        if (pShowWindow) pShowWindow(h, SW_RESTORE);
        else ShowWindow(h, SW_RESTORE);
    }
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    SetWindowLongPtrW(h, GWL_STYLE, g_fullStyle);
    SetWindowLongPtrW(h, GWL_EXSTYLE, g_fullExStyle);
    if (pSetWindowPos)
        pSetWindowPos(h, HWND_TOPMOST, 0, 0, sw, sh,
                      SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    else
        SetWindowPos(h, HWND_TOPMOST, 0, 0, sw, sh,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    EnforceLayout(h, true);
    InterlockedDecrement(&g_internalOp);
    BcLog(L"[Fullscreen] 已全屏置顶 hwnd=%p size=%dx%d", h, sw, sh);
}

// 真实状态判定：以屏幕矩形为准（免疫样式边缘情况），1004 原生切换 / 任何外部改动都能被识别
static bool IsEffectivelyFullscreen(HWND h) {
    if (!h || !IsWindow(h) || IsIconic(h)) return false;
    RECT r;
    if (!GetWindowRect(h, &r)) return true;
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    return r.left <= 2 && r.top <= 2 &&
           r.right - r.left >= sw - 2 && r.bottom - r.top >= sh - 2;
}

static LRESULT DoToggle(HWND h) {
    if (!h || !IsWindow(h)) return 0;
    // 按“真实状态”翻转而不是按内部标志：1004 原生切换 / 极域自己改过窗口后，
    // 这里的方向依然正确，两条路线（DLL 注入 / 1004 兜底）天然联动
    if (IsEffectivelyFullscreen(h)) {
        ApplyWindowed(h, false);
        return 1;   // 1 = 现在是窗口化
    }
    ApplyFullscreen(h);
    return 2;       // 2 = 现在是全屏
}

// 状态同步：以窗口真实样式/矩形为准重算内部状态标志，并对窗口化态补做内容等比适配
//（1004 原生窗口化不改内容子窗口布局，直接缩放会显示不全——这里补上）
static void SyncActualState(HWND h) {
    if (!h || !IsWindow(h)) return;
    if (InterlockedCompareExchange(&g_savedState, 0, 0) == 0 ||
        InterlockedCompareExchange(&g_detaching, 0, 0) != 0 ||
        InterlockedCompareExchange(&g_internalOp, 0, 0) != 0)
        return;
    bool win = !IsEffectivelyFullscreen(h);
    LONG was = InterlockedCompareExchange(&g_userFullscreen, 0, 0);
    LONG now = win ? 0 : 1;
    if (was != now)
        BcLog(L"[Sync] 跟随外部切换 -> %s", win ? L"窗口化" : L"全屏");
    InterlockedExchange(&g_userFullscreen, now);
    InterlockedExchange(&g_topState, now);
    if (win) {
        RememberWindowedRect(h);     // g_userFullscreen 已先置 0，能正常记录
        EnforceLayout(h, false);     // 内容子窗口随当前客户区等比适配（修 1004 显示不全）
    } else {
        EnforceLayout(h, true);
    }
}

static bool IsWindowedNow(HWND h) {
    if (!h || !IsWindow(h)) return false;
    if (IsIconic(h)) return true;
    LONG_PTR st = GetWindowLongPtrW(h, GWL_STYLE);
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if ((st & WS_CAPTION) != WS_CAPTION) return false;
    if ((st & WS_SYSMENU) == 0) return false;
    if (st & WS_POPUP) return false;
    if ((ex & WS_EX_TOPMOST) && !WantTopMost()) return false;
    return true;
}

// ========== 接管 / 还原 ==========
static void ComputeCenteredWindowRect(RECT* rc) {
    RECT wa = { 0, 0, 0, 0 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int aw = wa.right - wa.left, ah = wa.bottom - wa.top;
    if (aw <= 0) aw = GetSystemMetrics(SM_CXSCREEN);
    if (ah <= 0) ah = GetSystemMetrics(SM_CYSCREEN);
    int w = aw - 120; if (w > 1280) w = 1280; if (w < 480) w = aw;
    int hh = ah - 120; if (hh > 800) hh = 800; if (hh < 360) hh = ah;
    rc->left = wa.left + (aw - w) / 2;
    rc->top = wa.top + (ah - hh) / 2;
    rc->right = rc->left + w;
    rc->bottom = rc->top + hh;
}

static void DoAdopt(HWND h) {
    if (!h || !IsWindow(h)) return;
    if (InterlockedCompareExchange(&g_savedState, 0, 0) != 0) return;

    g_origStyle = GetWindowLongPtrW(h, GWL_STYLE);
    g_origExStyle = GetWindowLongPtrW(h, GWL_EXSTYLE);
    GetWindowRect(h, &g_origRect);
    g_origWasFullscreen = (IsNearFullscreen(h, 90) ||
                           ((g_origExStyle & WS_EX_TOPMOST) && (g_origStyle & WS_CAPTION) != WS_CAPTION)) ? TRUE : FALSE;

    LONG_PTR keep = g_origStyle & (WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
    g_winStyle = keep | WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    g_winExStyle = (g_origExStyle & ~(LONG_PTR)(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) | WS_EX_APPWINDOW;

    g_fullStyle = keep | WS_POPUP | WS_VISIBLE;
    g_fullExStyle = (g_origExStyle & ~(LONG_PTR)WS_EX_APPWINDOW) | WS_EX_TOPMOST;

    InterlockedExchange(&g_userFullscreen, 0);
    InterlockedExchange(&g_forceTopmost, 0);
    InterlockedExchange(&g_topState, 0);
    g_winRectValid = FALSE;
    g_winRect = g_origRect;

    AddBroadcastMenu(h);
    SubclassTree(h);
    SnapshotLayout(h);

    if (g_origWasFullscreen) {
        ComputeCenteredWindowRect(&g_winRect);
        g_winRectValid = TRUE;
        ApplyWindowed(h, false);
    } else {
        // 接管时已经是自定义窗口状态（比如用户先手动窗口化）：保留位置，仅去置顶
        if ((g_origExStyle & WS_EX_TOPMOST) || !IsWindowedNow(h)) {
            ApplyWindowed(h, false);
        } else {
            g_winRect = g_origRect;
            g_winRectValid = TRUE;
            EnforceLayout(h, false);
        }
    }
    InterlockedExchange(&g_savedState, 1);
    BcLog(L"[Adopt] 接管广播窗口 hwnd=%p origStyle=0x%08X origEx=0x%08X origFull=%d",
          h, (unsigned)g_origStyle, (unsigned)g_origExStyle, (int)g_origWasFullscreen);
}

static void ApplyOriginalState(HWND h) {
    if (!h || !IsWindow(h)) return;
    if (InterlockedCompareExchange(&g_savedState, 0, 0) == 0) return;
    InterlockedIncrement(&g_internalOp);
    SetWindowLongPtrW(h, GWL_STYLE, g_origStyle);
    SetWindowLongPtrW(h, GWL_EXSTYLE, g_origExStyle);
    HWND z = (g_origExStyle & WS_EX_TOPMOST) ? HWND_TOPMOST : HWND_NOTOPMOST;
    RECT r = g_origRect;
    if (pSetWindowPos)
        pSetWindowPos(h, z, r.left, r.top, r.right - r.left, r.bottom - r.top,
                      SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    else
        SetWindowPos(h, z, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    EnforceLayout(h, false);
    InterlockedExchange(&g_userFullscreen, 0);
    InterlockedExchange(&g_forceTopmost, 0);
    InterlockedExchange(&g_topState, 0);
    InterlockedDecrement(&g_internalOp);
    BcLog(L"[Unload] 已恢复广播窗口原始状态 hwnd=%p", h);
}

static void ClearTargetState(HWND h) {
    if (h && IsWindow(h)) RemoveBroadcastMenu(h);
    RemoveSubEntry(h);
    if (GetTarget() == h) {
        SetTarget(NULL);
        InterlockedExchange(&g_savedState, 0);
        EnterCriticalSection(&g_cs);
        g_layoutCount = 0;
        LeaveCriticalSection(&g_cs);
        g_origTargetProc = NULL;
        g_winRectValid = FALSE;
        InterlockedExchange(&g_userFullscreen, 0);
        InterlockedExchange(&g_forceTopmost, 0);
        InterlockedExchange(&g_topState, 0);
    }
}

// ========== 窗口过程（目标窗口及其后代共用，均在其 UI 线程执行） ==========
static DWORD CleanupAllFromUi(HWND h);
static LRESULT CALLBACK TargetWndProc(HWND hWnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    HWND target = GetTarget();
    bool isTarget = (hWnd == target);
    WNDPROC orig = isTarget ? g_origTargetProc : FindOrig(hWnd);

    if (isTarget) {
        // ---- 本 DLL 内部消息 ----
        if (uMsg == WM_BC_ADOPT) {
            DoAdopt(hWnd);
            return 0;
        }
        if (uMsg == WM_BC_WINDOWIZE) {
            InterlockedExchange(&g_postedWindowize, 0);
            // 1004 原生切换宽限期：极域刚被用户/原生路线动过时让路，不抢回去
            DWORD nt = (DWORD)InterlockedCompareExchange(&g_nativeToggleTick, 0, 0);
            if (nt && GetTickCount() - nt < 2000) return 0;
            if (InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
                InterlockedCompareExchange(&g_userFullscreen, 0, 0) == 0 &&
                InterlockedCompareExchange(&g_detaching, 0, 0) == 0) {
                if (!IsWindowedNow(hWnd)) {
                    BcLog(L"[Windowed] 检测到窗口被改回全屏/置顶，重新压回窗口化 hwnd=%p", hWnd);
                    ApplyWindowed(hWnd, false);
                } else {
                    EnforceLayout(hWnd, false);
                }
            }
            return 0;
        }
        if (uMsg == WM_BC_SYNC) {
            SyncActualState(hWnd);
            return 0;
        }
        if (uMsg == WM_TIMER && wParam == BC_SYNC_TIMER_ID) {
            KillTimer(hWnd, BC_SYNC_TIMER_ID);
            SyncActualState(hWnd);   // 极域异步改完样式后的补同步
            return 0;
        }
        if (uMsg == WM_BC_TOGGLE_ESC) {
            if (InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
                InterlockedCompareExchange(&g_detaching, 0, 0) == 0) {
                LRESULT r = DoToggle(hWnd);
                BcLog(L"[Esc] 切换到 %s", r == 1 ? L"窗口化非置顶" : L"全屏置顶");
            }
            return 0;
        }
        if (uMsg == WM_BC_UNLOAD) {
            ApplyOriginalState(hWnd);
            RemoveBroadcastMenu(hWnd);
            InterlockedExchange(&g_savedState, 0);
            if (g_origTargetProc) {
                SetWindowLongPtrW(hWnd, GWLP_WNDPROC, (LONG_PTR)g_origTargetProc);
            }
            SetTarget(NULL);
            return 0x1234;
        }
        if (g_msgUnload != 0 && uMsg == g_msgUnload) {
            // 外部（客户端“恢复广播控制”/工具包卸载）请求卸载：在 UI 线程内完成全部清理
            return CleanupAllFromUi(hWnd);
        }
        if (uMsg == g_msgToggle && g_msgToggle != 0) {
            if (InterlockedCompareExchange(&g_savedState, 0, 0) == 0 ||
                InterlockedCompareExchange(&g_detaching, 0, 0) != 0)
                return 0;
            return DoToggle(hWnd);
        }

        // 1004 原生切换联动：极域自带的“全屏/还原”按钮（或工具包 1004 兜底）经过这里。
        // 放行给极域处理完后立即 + 延迟各同步一次，让 DLL 内部状态跟随真实窗口状态，
        // 并在原生窗口化后补做内容等比适配（否则内容显示不全）
        if (uMsg == WM_COMMAND && LOWORD(wParam) == 1004 &&
            InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
            InterlockedCompareExchange(&g_detaching, 0, 0) == 0) {
            InterlockedExchange(&g_nativeToggleTick, (LONG)GetTickCount());
            LRESULT r = orig ? CallWindowProcW(orig, hWnd, uMsg, wParam, lParam)
                             : DefWindowProcW(hWnd, uMsg, wParam, lParam);
            PostMessageW(hWnd, WM_BC_SYNC, 0, 0);
            SetTimer(hWnd, BC_SYNC_TIMER_ID, 600, NULL);
            BcLog(L"[1004] 原生切换放行并排队同步 hwnd=%p", hWnd);
            return r;
        }

        if (uMsg == WM_SYSCOMMAND) {
            WORD cmd = LOWORD(wParam);
            if (cmd == IDM_BC_FULLSCREEN) {
                if (InterlockedCompareExchange(&g_savedState, 0, 0) != 0)
                    ApplyFullscreen(hWnd);
                BcLog(L"[Menu] 全屏化 hwnd=%p", hWnd);
                return 0;
            }
            if (cmd == IDM_BC_WINDOWED) {
                if (InterlockedCompareExchange(&g_savedState, 0, 0) != 0)
                    ApplyWindowed(hWnd, false);
                BcLog(L"[Menu] 窗口化 hwnd=%p", hWnd);
                return 0;
            }
            if (cmd == IDM_BC_DESTROY) {
                BcLog(L"[Menu] 销毁广播窗口 hwnd=%p", hWnd);
                BOOL ok = DestroyWindow(hWnd);
                if (!ok) {
                    // 兜底：挂到隐藏父窗口下再销毁（老办法）
                    HWND hParent = CreateWindowExW(
                        WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED,
                        L"Static", L"", WS_POPUP, 0, 0, 0, 0,
                        NULL, NULL, g_hSelf, NULL);
                    if (hParent) {
                        SetParent(hWnd, hParent);
                        DestroyWindow(hParent);
                    }
                }
                return 0;
            }
        }

        if (uMsg == WM_SIZE) {
            LRESULT r = orig ? CallWindowProcW(orig, hWnd, uMsg, wParam, lParam)
                             : DefWindowProcW(hWnd, uMsg, wParam, lParam);
            if (InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
                InterlockedCompareExchange(&g_internalOp, 0, 0) == 0 &&
                wParam != SIZE_MINIMIZED) {
                int cw = LOWORD(lParam), ch = HIWORD(lParam);
                if (cw != g_lastClientW || ch != g_lastClientH) {
                    g_lastClientW = cw;
                    g_lastClientH = ch;
                    EnforceLayout(hWnd, false);
                }
            }
            return r;
        }

        if (uMsg == WM_WINDOWPOSCHANGED) {
            LRESULT r = orig ? CallWindowProcW(orig, hWnd, uMsg, wParam, lParam)
                             : DefWindowProcW(hWnd, uMsg, wParam, lParam);
            if (InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
                InterlockedCompareExchange(&g_internalOp, 0, 0) == 0) {
                RememberWindowedRect(hWnd);
            }
            return r;
        }

        if (uMsg == WM_EXITSIZEMOVE) {
            LRESULT r = orig ? CallWindowProcW(orig, hWnd, uMsg, wParam, lParam)
                             : DefWindowProcW(hWnd, uMsg, wParam, lParam);
            if (InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
                InterlockedCompareExchange(&g_internalOp, 0, 0) == 0) {
                RememberWindowedRect(hWnd);
                EnforceLayout(hWnd, false);
            }
            return r;
        }

        if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) {
            if (wParam == VK_ESCAPE && (lParam & 0x40000000) == 0 &&
                InterlockedCompareExchange(&g_savedState, 0, 0) != 0) {
                LRESULT r = DoToggle(hWnd);
                BcLog(L"[Esc] (窗口消息) 切换到 %s", r == 1 ? L"窗口化非置顶" : L"全屏置顶");
                return 0;
            }
        }

        if (uMsg == WM_NCDESTROY) {
            if (orig) CallWindowProcW(orig, hWnd, uMsg, wParam, lParam);
            BcLog(L"[Cleanup] 广播窗口销毁 hwnd=%p", hWnd);
            ClearTargetState(hWnd);
            return 0;
        }
    } else {
        // ---- 子窗口 ----
        if ((uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN) && wParam == VK_ESCAPE &&
            (lParam & 0x40000000) == 0 && target && IsWindow(target) &&
            InterlockedCompareExchange(&g_savedState, 0, 0) != 0) {
            PostMessageW(target, WM_BC_TOGGLE_ESC, 0, 0);
            return 0;
        }
        if (uMsg == WM_NCDESTROY) {
            if (orig) CallWindowProcW(orig, hWnd, uMsg, wParam, lParam);
            RemoveSubEntry(hWnd);
            return 0;
        }
    }

    if (orig) return CallWindowProcW(orig, hWnd, uMsg, wParam, lParam);
    return DefWindowProcW(hWnd, uMsg, wParam, lParam);
}

// ========== 查找广播窗口 ==========
struct FIND_BROADCAST_CTX {
    DWORD pid;
    HWND  byTitle;
    HWND  byFullscreen;
};

static BOOL CALLBACK FindBroadcastEnumProc(HWND h, LPARAM lp) {
    FIND_BROADCAST_CTX* c = (FIND_BROADCAST_CTX*)lp;
    if (!IsWindowVisible(h)) return TRUE;
    if (GetWindowProcessId(h) != c->pid) return TRUE;

    wchar_t title[160] = { 0 };
    GetWindowTextW(h, title, 159);

    // 黑屏窗口（标题含黑屏/BlackScreen，或已被黑屏窗口化逻辑接管）绝不当作广播窗口
    if (wcsstr(title, L"黑屏") != NULL) return TRUE;
    if (wcsstr(title, L"BlackScreen") != NULL || wcsstr(title, L"Blackscreen") != NULL) return TRUE;
    if (GetPropW(h, L"SealBlackWindowed") != NULL) return TRUE;

    if (wcscmp(title, L"屏幕广播") == 0 ||
        wcscmp(title, L"窗口化屏幕") == 0 ||
        EndsWith(title, L" 窗口化屏幕")) {
        c->byTitle = h;
        return FALSE;
    }

    // 通配回退：本进程内可见的近全屏置顶顶层窗口
    if (!c->byFullscreen) {
        LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
        if (style & WS_CHILD) return TRUE;
        if (GetWindow(h, GW_OWNER) != NULL) return TRUE;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if (!(ex & WS_EX_TOPMOST)) return TRUE;
        if (IsNearFullscreen(h, 95)) c->byFullscreen = h;
    }
    return TRUE;
}

static HWND FindBroadcastWindow(void) {
    if (g_pid == 0) return NULL;
    FIND_BROADCAST_CTX ctx = { g_pid, NULL, NULL };
    EnumWindows(FindBroadcastEnumProc, (LPARAM)&ctx);
    if (ctx.byTitle) return ctx.byTitle;
    return ctx.byFullscreen;
}

static void AdoptTarget(HWND h) {
    SetTarget(h);
    InterlockedExchange(&g_savedState, 0);
    InterlockedExchange(&g_userFullscreen, 0);
    InterlockedExchange(&g_forceTopmost, 0);
    InterlockedExchange(&g_topState, 0);
    g_winRectValid = FALSE;
    SubclassOne(h);
    PostMessageW(h, WM_BC_ADOPT, 0, 0);
    BcLog(L"[Adopt] 请求接管 hwnd=%p", h);
}

// ========== 窗口循环线程 ==========
static DWORD WINAPI WindowedLoopProc(LPVOID) {
    BcLog(L"[Loop] 线程启动");
    DWORD lastPost = 0;
    while (WaitForSingleObject(g_hStopEvent, 100) == WAIT_TIMEOUT) {
        if (InterlockedCompareExchange(&g_running, 0, 0) == 0) break;
        if (InterlockedCompareExchange(&g_detaching, 0, 0) != 0) break;

        HWND h = GetTarget();
        if (h && !IsWindow(h)) {
            ClearTargetState(h);
            h = NULL;
        }
        if (!h) {
            HWND found = FindBroadcastWindow();
            if (found) AdoptTarget(found);
            continue;
        }
        if (InterlockedCompareExchange(&g_savedState, 0, 0) == 0) {
            PostMessageW(h, WM_BC_ADOPT, 0, 0);
            continue;
        }
        if (InterlockedCompareExchange(&g_userFullscreen, 0, 0) != 0) continue;

        if (!IsWindowedNow(h)) {
            DWORD now = GetTickCount();
            // 1004 原生切换宽限期：不把用户刚用原生按钮切出来的全屏抢回窗口化
            DWORD nt = (DWORD)InterlockedCompareExchange(&g_nativeToggleTick, 0, 0);
            if (nt && now - nt < 2000) continue;
            if (now - lastPost >= 250) {
                lastPost = now;
                PostMessageW(h, WM_BC_WINDOWIZE, 0, 0);
            }
        }
    }
    BcLog(L"[Loop] 线程退出");
    if (g_hLoopDone) SetEvent(g_hLoopDone);
    return 0;
}

// ========== 低级键盘钩子（Esc 切换） ==========
static HHOOK g_kbHook = NULL;
static bool  g_escHeld = false;

static LRESULT CALLBACK LlKbProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        const KBDLLHOOKSTRUCT* kb = (const KBDLLHOOKSTRUCT*)lParam;
        if (kb && kb->vkCode == VK_ESCAPE) {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                HWND h = GetTarget();
                if (h && IsWindow(h) &&
                    InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
                    InterlockedCompareExchange(&g_detaching, 0, 0) == 0) {
                    HWND fg = GetForegroundWindow();
                    HWND root = fg ? GetAncestor(fg, GA_ROOT) : NULL;
                    bool onTarget = (fg && (fg == h || root == h || IsChild(h, fg)));
                    if (onTarget) {
                        if (!g_escHeld) {
                            g_escHeld = true;
                            PostMessageW(h, WM_BC_TOGGLE_ESC, 0, 0);
                        }
                        return 1;   // 吞掉，避免极域自己把 Esc 当退出广播/黑屏
                    }
                    // 全局 Esc：焦点不在广播窗口上也能切换。
                    // 不吞键（当前焦点程序照常收到 Esc）；焦点在黑屏窗口上时让路给
                    // 工具包的黑屏 Esc 逻辑（靠 SealBlackWindowed 属性识别），避免一次按键双触发
                    if (root && GetPropW(root, L"SealBlackWindowed") != NULL) {
                        // 黑屏窗口前台：广播不响应，键照常传递
                    } else if (!g_escHeld) {
                        g_escHeld = true;
                        PostMessageW(h, WM_BC_TOGGLE_ESC, 0, 0);
                    }
                }
            } else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
                g_escHeld = false;
            }
        }
    }
    return CallNextHookEx(g_kbHook, nCode, wParam, lParam);
}

static DWORD WINAPI KbThreadProc(LPVOID) {
    g_kbHook = SetWindowsHookExW(WH_KEYBOARD_LL, LlKbProc, g_hSelf, 0);
    BcLog(L"[Esc] 低级键盘钩子 %s hook=%p err=%lu",
          g_kbHook ? L"已安装" : L"安装失败", g_kbHook, GetLastError());
    MSG msg;
    // 先强制创建消息队列，再通知就绪
    PeekMessageW(&msg, NULL, WM_USER, WM_USER, PM_NOREMOVE);
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g_kbHook) { UnhookWindowsHookEx(g_kbHook); g_kbHook = NULL; }
    if (g_hKbDone) SetEvent(g_hKbDone);
    return 0;
}

static void StartKbThread(void) {
    if (g_hKbDone) ResetEvent(g_hKbDone);
    HANDLE th = CreateThread(NULL, 0, KbThreadProc, NULL, 0, &g_kbThreadId);
    if (th) CloseHandle(th);
    else BcLog(L"[Esc] 创建键盘钩子线程失败 err=%lu", GetLastError());
}

static void StopKbThread(void) {
    if (g_kbThreadId) {
        PostThreadMessageW(g_kbThreadId, WM_QUIT, 0, 0);
        if (g_hKbDone) WaitForSingleObject(g_hKbDone, 1500);
        g_kbThreadId = 0;
    }
}

// ========== API Hooks ==========
// 黑屏窗口保护（与旧版一致）
static bool IsBlackManaged(HWND h) {
    return h != NULL && GetPropW(h, L"SealBlackWindowed") != NULL;
}
static bool IsBlackWindowedNow(HWND h) {
    if (!IsBlackManaged(h)) return false;
    if (IsIconic(h)) return true;
    LONG style = GetWindowLongW(h, GWL_STYLE);
    return ((style & WS_CAPTION) == WS_CAPTION) && ((style & WS_POPUP) == 0);
}
static void BcLogBlackThrottled(const wchar_t* what, HWND h) {
    static DWORD s_last = 0;
    DWORD now = GetTickCount();
    if (now - s_last >= 2000) {
        s_last = now;
        BcLog(L"[BlackGuard] %ls 黑屏窗口保持窗口化非置顶 hwnd=%p", what, h);
    }
}
static void BcLogThrottled(const wchar_t* what, HWND h) {
    static DWORD s_last = 0;
    DWORD now = GetTickCount();
    if (now - s_last >= 2000) {
        s_last = now;
        BcLog(L"[Focus] %ls hwnd=%p", what, h);
    }
}
static const LONG kBlackFrameBits = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;

static BOOL WINAPI HookSetWindowPos(HWND hWnd, HWND hWndInsertAfter,
                                    int X, int Y, int cx, int cy, UINT uFlags) {
    // 0) 焦点保护：应用置位/显示「窗口化或最小化」的广播/黑屏窗口时，
    //    未带 SWP_NOACTIVATE 会顺带激活窗口抢走焦点（SetWindowPos 对最小化
    //    窗口给定尺寸还会把它拉起来）。这里统一补上 NOACTIVATE。
    if (InterlockedCompareExchange(&g_internalOp, 0, 0) == 0 &&
        InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
        InterlockedCompareExchange(&g_userFullscreen, 0, 0) == 0 &&
        hWnd != NULL) {
        bool quietManaged = false;
        if (hWnd == GetTarget())
            quietManaged = IsIconic(hWnd) ||
                ((GetWindowLongW(hWnd, GWL_STYLE) & WS_CAPTION) == WS_CAPTION);
        else if (IsBlackManaged(hWnd) && IsBlackWindowedNow(hWnd))
            quietManaged = true;
        if (quietManaged) {
            uFlags |= SWP_NOACTIVATE;
            BcLogThrottled(L"SetWindowPos(补NOACTIVATE)", hWnd);
        }
    }
    // 1) 黑屏窗口
    if (IsBlackManaged(hWnd) && IsBlackWindowedNow(hWnd)) {
        bool changed = false;
        if (!(uFlags & SWP_NOZORDER) && hWndInsertAfter == HWND_TOPMOST) {
            hWndInsertAfter = HWND_NOTOPMOST;
            changed = true;
        }
        if (!(uFlags & SWP_NOSIZE)) {
            int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
            if (cx >= sw - 8 || cy >= sh - 8) {
                uFlags |= SWP_NOSIZE | SWP_NOMOVE;
                changed = true;
            }
        }
        if (changed) BcLogBlackThrottled(L"SetWindowPos", hWnd);
        return pSetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
    }

    if (InterlockedCompareExchange(&g_internalOp, 0, 0) != 0)
        return pSetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);

    HWND target = GetTarget();
    if (hWnd != NULL && target != NULL) {
        // 2) 广播窗口自身
        if (hWnd == target && InterlockedCompareExchange(&g_savedState, 0, 0) != 0) {
            bool wantTop = WantTopMost();
            bool userFull = InterlockedCompareExchange(&g_userFullscreen, 0, 0) != 0;
            if (!(uFlags & SWP_NOZORDER)) {
                if (hWndInsertAfter == HWND_TOPMOST && !wantTop) hWndInsertAfter = HWND_NOTOPMOST;
                else if (hWndInsertAfter == HWND_NOTOPMOST && wantTop) hWndInsertAfter = HWND_TOPMOST;
            }
            if (!userFull && !(uFlags & SWP_NOSIZE)) {
                int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
                if ((cx >= sw - 8 && cy >= sh - 8) || cx <= 0 || cy <= 0) {
                    // 应用试图把广播窗口重新拉成全屏尺寸：保持当前窗口化位置/大小
                    uFlags |= SWP_NOSIZE | SWP_NOMOVE;
                    BcLog(L"[Guard] 拦截应用 SetWindowPos 全屏化广播窗口 (%dx%d)", cx, cy);
                }
            }
            return pSetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
        }
        // 3) 广播窗口的后代（内容子窗口等）：窗口化状态下按归一化布局改写应用的重排
        if (InterlockedCompareExchange(&g_userFullscreen, 0, 0) == 0 &&
            hWnd != target && IsDescendantOf(hWnd, target)) {
            if (!((uFlags & SWP_NOMOVE) && (uFlags & SWP_NOSIZE))) {
                RECT exp;
                if (ExpectedChildRect(hWnd, &exp)) {
                    X = exp.left;
                    Y = exp.top;
                    cx = exp.right - exp.left;
                    cy = exp.bottom - exp.top;
                    uFlags &= ~(UINT)(SWP_NOMOVE | SWP_NOSIZE);
                    return pSetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
                }
            }
        }
    }
    return pSetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
}

static BOOL WINAPI HookShowWindow(HWND hWnd, int nCmdShow) {
    if (InterlockedCompareExchange(&g_internalOp, 0, 0) == 0 &&
        hWnd != NULL && hWnd == GetTarget() &&
        InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
        InterlockedCompareExchange(&g_userFullscreen, 0, 0) == 0) {
        // 窗口化状态下，应用只能「显示但不激活」：SW_SHOW / SW_SHOWNORMAL /
        // SW_RESTORE / SW_SHOWDEFAULT / SW_SHOWMAXIMIZED / SW_MAXIMIZE 都会
        // 顺带把焦点抢走，统一改写；最小化状态则保持最小化不拉起。
        bool activating = (nCmdShow == SW_SHOWNORMAL || nCmdShow == SW_SHOW ||
                           nCmdShow == SW_RESTORE || nCmdShow == SW_SHOWDEFAULT ||
                           nCmdShow == SW_SHOWMAXIMIZED || nCmdShow == SW_MAXIMIZE);
        if (activating)
            nCmdShow = IsIconic(hWnd) ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE;
    }
    return pShowWindow(hWnd, nCmdShow);
}

static bool IsMessageAllowed(HWND hWnd) {
    if (hWnd == NULL) return false;
    if (GetWindowProcessId(hWnd) == g_pid) return true;
    return false;
}

static BOOL WINAPI HookPostMessageW(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    if (IsMessageAllowed(hWnd)) return pPostMessageW(hWnd, Msg, wParam, lParam);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
static BOOL WINAPI HookPostMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    if (IsMessageAllowed(hWnd)) return pPostMessageA(hWnd, Msg, wParam, lParam);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
static LRESULT WINAPI HookSendMessageW(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    if (IsMessageAllowed(hWnd)) return pSendMessageW(hWnd, Msg, wParam, lParam);
    SetLastError(ERROR_ACCESS_DENIED);
    return 0;
}
static LRESULT WINAPI HookSendMessageA(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam) {
    if (IsMessageAllowed(hWnd)) return pSendMessageA(hWnd, Msg, wParam, lParam);
    SetLastError(ERROR_ACCESS_DENIED);
    return 0;
}
static BOOL WINAPI HookSetForegroundWindow(HWND hWnd) {
    // 全屏接管态放行（用户主动全屏化后，极域把广播窗口带到前台属正常行为）；
    // 其余一律拒绝，防止窗口化/最小化的广播窗口（或其它窗口）抢焦点。
    bool allow = false;
    if (hWnd != NULL && hWnd == GetTarget() &&
        InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
        InterlockedCompareExchange(&g_userFullscreen, 0, 0) != 0)
        allow = true;
    if (hWnd != NULL && IsBlackManaged(hWnd) && !IsBlackWindowedNow(hWnd))
        allow = true;
    if (!allow) {
        BcLogThrottled(L"SetForegroundWindow(拦截)", hWnd);
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return pSetForegroundWindow(hWnd);
}
static BOOL WINAPI HookBringWindowToTop(HWND hWnd) {
    (void)hWnd;
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
static BOOL WINAPI HookExitWindowsEx(UINT uFlags, DWORD dwReason) {
    (void)uFlags; (void)dwReason;
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}
static LONG WINAPI HookChangeDisplaySettingsW(DEVMODEW* lpDevMode, DWORD dwFlags) {
    (void)lpDevMode; (void)dwFlags;
    SetLastError(ERROR_ACCESS_DENIED);
    return DISP_CHANGE_FAILED;
}

static LONG HandleSetWindowLong(HWND hWnd, int nIndex, LONG dwNewLong) {
    // 黑屏窗口
    if (IsBlackManaged(hWnd) && IsBlackWindowedNow(hWnd)) {
        if (nIndex == GWL_STYLE) {
            LONG cur = GetWindowLongW(hWnd, GWL_STYLE);
            LONG frame = cur & kBlackFrameBits;
            if (frame) {
                LONG ns = (dwNewLong & ~(WS_POPUP | kBlackFrameBits)) | frame;
                if (ns != dwNewLong) {
                    BcLogBlackThrottled(L"SetWindowLong(STYLE)", hWnd);
                    dwNewLong = ns;
                }
            }
        } else if (nIndex == GWL_EXSTYLE && (dwNewLong & WS_EX_TOPMOST)) {
            dwNewLong &= ~WS_EX_TOPMOST;
            BcLogBlackThrottled(L"SetWindowLong(EXSTYLE)", hWnd);
        }
        return dwNewLong;
    }
    if (InterlockedCompareExchange(&g_internalOp, 0, 0) != 0)
        return dwNewLong;

    HWND target = GetTarget();
    if (hWnd != NULL && hWnd == target &&
        InterlockedCompareExchange(&g_savedState, 0, 0) != 0 &&
        InterlockedCompareExchange(&g_userFullscreen, 0, 0) == 0) {
        if (nIndex == GWL_STYLE) {
            LONG frame = (LONG)(g_winStyle & (WS_CAPTION | WS_SYSMENU | WS_THICKFRAME |
                                              WS_MINIMIZEBOX | WS_MAXIMIZEBOX));
            LONG ns = (dwNewLong & ~(LONG)WS_POPUP) | frame;
            if (ns != dwNewLong) {
                BcLog(L"[Guard] 拦截应用 SetWindowLong(STYLE=0x%08X -> 0x%08X)", (unsigned)dwNewLong, (unsigned)ns);
                dwNewLong = ns;
            }
        } else if (nIndex == GWL_EXSTYLE) {
            if (WantTopMost()) dwNewLong |= WS_EX_TOPMOST;
            else dwNewLong &= ~(LONG)WS_EX_TOPMOST;
        }
    }
    return dwNewLong;
}

static LONG WINAPI HookSetWindowLongW(HWND hWnd, int nIndex, LONG dwNewLong) {
    return pSetWindowLongW(hWnd, nIndex, HandleSetWindowLong(hWnd, nIndex, dwNewLong));
}
static LONG WINAPI HookSetWindowLongA(HWND hWnd, int nIndex, LONG dwNewLong) {
    return pSetWindowLongA(hWnd, nIndex, HandleSetWindowLong(hWnd, nIndex, dwNewLong));
}

// ========== 安装 / 卸载 ==========
static BOOL InstallHooks(void) {
    if (g_detaching) return FALSE;
    if (MH_Initialize() != MH_OK) {
        BcLog(L"[Hooks] MinHook 初始化失败");
        return FALSE;
    }
    g_pid = GetCurrentProcessId();
    int ok = 0, fail = 0;
#define INSTALL_ONE(mod, name, detour, origPtr) do { \
        MH_STATUS st = MH_CreateHookApi((mod), (name), (LPVOID)(detour), (LPVOID*)(origPtr)); \
        if (st == MH_OK) ++ok; else { ++fail; BcLog(L"[Hooks] 创建 %ls 钩子失败 st=%d", L##name, (int)st); } \
    } while (0)

    INSTALL_ONE(L"user32", "SetWindowPos", HookSetWindowPos, &pSetWindowPos);
    INSTALL_ONE(L"user32", "ShowWindow", HookShowWindow, &pShowWindow);
    INSTALL_ONE(L"user32", "PostMessageW", HookPostMessageW, &pPostMessageW);
    INSTALL_ONE(L"user32", "PostMessageA", HookPostMessageA, &pPostMessageA);
    INSTALL_ONE(L"user32", "SendMessageW", HookSendMessageW, &pSendMessageW);
    INSTALL_ONE(L"user32", "SendMessageA", HookSendMessageA, &pSendMessageA);
    INSTALL_ONE(L"user32", "SetForegroundWindow", HookSetForegroundWindow, &pSetForegroundWindow);
    INSTALL_ONE(L"user32", "BringWindowToTop", HookBringWindowToTop, &pBringWindowToTop);
    INSTALL_ONE(L"user32", "ExitWindowsEx", HookExitWindowsEx, &pExitWindowsEx);
    INSTALL_ONE(L"user32", "ChangeDisplaySettingsW", HookChangeDisplaySettingsW, &pChangeDisplaySettingsW);
    INSTALL_ONE(L"user32", "SetWindowLongW", HookSetWindowLongW, &pSetWindowLongW);
    INSTALL_ONE(L"user32", "SetWindowLongA", HookSetWindowLongA, &pSetWindowLongA);
#undef INSTALL_ONE

    if (ok == 0 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        BcLog(L"[Hooks] 启用钩子失败 ok=%d fail=%d", ok, fail);
        MH_Uninitialize();
        return FALSE;
    }
    BcLog(L"[Hooks] 已安装钩子 ok=%d fail=%d", ok, fail);
    return TRUE;
}

// 在目标窗口 UI 线程内执行完整清理（由注册消息 BroadcastCtrl.Unload 触发）。
// 返回 0x1234 表示已清理完毕，调用方可以安全 FreeLibrary。
// 注意：Esc 被低层键盘钩子吞掉后，user32 会 pin 住钩子模块，此时仅靠 FreeLibrary
// 触发 DllMain(PROCESS_DETACH) 可能根本不会执行；所以卸载前必须先发这条消息，
// 在 DLL 仍可正常执行时把线程、钩子、子类化、窗口状态全部还原。
static DWORD CleanupAllFromUi(HWND h) {
    if (InterlockedExchange(&g_cleaned, 1) != 0) return 0x1234;
    InterlockedExchange(&g_detaching, 1);
    BcLog(L"[Unload] 收到卸载消息，开始清理 hwnd=%p", h);

    // 1) 停掉窗口循环线程与低级键盘钩子线程（后者退出时会 UnhookWindowsHookEx，解除 user32 对模块的 pin）
    InterlockedExchange(&g_running, 0);
    if (g_hStopEvent) SetEvent(g_hStopEvent);
    if (g_hWindowThread) {
        if (g_hLoopDone) WaitForSingleObject(g_hLoopDone, 1500);
        CloseHandle(g_hWindowThread);
        g_hWindowThread = NULL;
    }
    StopKbThread();

    // 2) 把广播窗口恢复成接管前的原始样式/位置，并移除系统菜单项
    if (h && IsWindow(h)) {
        ApplyOriginalState(h);
        RemoveBroadcastMenu(h);
    }

    // 3) 还原所有被本 DLL 子类化的窗口过程（包含当前正在执行的目标窗口本身）
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_subCount; ++i) {
        HWND sw = g_subs[i].hwnd;
        if (IsWindow(sw)) {
            WNDPROC cur = (WNDPROC)GetWindowLongPtrW(sw, GWLP_WNDPROC);
            if (cur == TargetWndProc)
                SetWindowLongPtrW(sw, GWLP_WNDPROC, (LONG_PTR)g_subs[i].orig);
            RemovePropW(sw, MENU_PROP);
        }
    }
    g_subCount = 0;
    g_layoutCount = 0;
    LeaveCriticalSection(&g_cs);
    g_origTargetProc = NULL;
    g_menuAdded = FALSE;
    g_menuBaseCount = 0;
    g_winRectValid = FALSE;

    // 4) 摘掉 MinHook 钩子（之后再 FreeLibrary，模块没被 pin 时就能真正卸载）
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    InterlockedExchange(&g_hooksInstalled, 0);

    // 5) 清空全局状态
    SetTarget(NULL);
    InterlockedExchange(&g_savedState, 0);
    InterlockedExchange(&g_userFullscreen, 0);
    InterlockedExchange(&g_forceTopmost, 0);
    InterlockedExchange(&g_topState, 0);
    InterlockedExchange(&g_postedWindowize, 0);
    BcLog(L"[Unload] 清理完成：窗口已还原、菜单已移除、子类化已恢复、钩子已卸载");
    return 0x1234;
}

static void UninstallHooksInternal(void) {
    InterlockedExchange(&g_running, 0);
    if (g_hStopEvent) SetEvent(g_hStopEvent);
    if (g_hWindowThread) {
        if (g_hLoopDone) WaitForSingleObject(g_hLoopDone, 1500);
        CloseHandle(g_hWindowThread);
        g_hWindowThread = NULL;
    }
    StopKbThread();

    // 请目标窗口 UI 线程把窗口恢复原样（同步；超时则本线程兜底）
    HWND h = GetTarget();
    if (h && IsWindow(h)) {
        DWORD_PTR res = 0;
        LRESULT sent = SendMessageTimeoutW(h, WM_BC_UNLOAD, 0, 0,
                                           SMTO_ABORTIFHUNG, 600, &res);
        if (sent == 0 || res != 0x1234) {
            ApplyOriginalState(h);
            RemoveBroadcastMenu(h);
        }
    }

    // 恢复所有剩余子类化
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < g_subCount; ++i) {
        HWND sw = g_subs[i].hwnd;
        if (IsWindow(sw)) {
            WNDPROC cur = (WNDPROC)GetWindowLongPtrW(sw, GWLP_WNDPROC);
            if (cur == TargetWndProc)
                SetWindowLongPtrW(sw, GWLP_WNDPROC, (LONG_PTR)g_subs[i].orig);
            RemovePropW(sw, MENU_PROP);
        }
    }
    g_subCount = 0;
    g_layoutCount = 0;
    LeaveCriticalSection(&g_cs);
    g_origTargetProc = NULL;

    if (pSetWindowPos) {
        // 还原 MinHook
    }
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    SetTarget(NULL);
    InterlockedExchange(&g_savedState, 0);
    InterlockedExchange(&g_userFullscreen, 0);
    InterlockedExchange(&g_forceTopmost, 0);
    InterlockedExchange(&g_topState, 0);
    BcLog(L"[Hooks] 钩子已卸载");
}

static void InitWorkerBody(void) {
    if (InterlockedCompareExchange(&g_detaching, 0, 0) != 0) return;
    g_msgToggle = RegisterWindowMessageW(TOGGLE_MSG_NAME);
    if (!g_msgUnload) g_msgUnload = RegisterWindowMessageW(UNLOAD_MSG_NAME);
    if (!InstallHooks()) return;
    InterlockedExchange(&g_hooksInstalled, 1);
    if (InterlockedCompareExchange(&g_detaching, 0, 0) != 0) {
        if (InterlockedExchange(&g_hooksInstalled, 0) != 0)
            UninstallHooksInternal();
        return;
    }
    StartKbThread();
    InterlockedExchange(&g_running, 1);
    DWORD tid = 0;
    g_hWindowThread = CreateThread(NULL, 0, WindowedLoopProc, NULL, 0, &tid);
    if (!g_hWindowThread) {
        InterlockedExchange(&g_running, 0);
        BcLog(L"[Loop] 创建线程失败 err=%lu", GetLastError());
    }
}

static DWORD WINAPI InitWorkerProc(LPVOID) {
    InitWorkerBody();
    if (g_hWorkerDone) SetEvent(g_hWorkerDone);
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved) {
    switch (reason) {
    case DLL_PROCESS_ATTACH: {
        DisableThreadLibraryCalls(hModule);
        g_hSelf = hModule;
        InitializeCriticalSection(&g_cs);
        InitializeCriticalSection(&g_logCs);
        g_pid = GetCurrentProcessId();
        InterlockedExchange(&g_logReady, 1);
        g_hStopEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        g_hLoopDone = CreateEventW(NULL, TRUE, FALSE, NULL);
        g_hWorkerDone = CreateEventW(NULL, TRUE, FALSE, NULL);
        g_hKbDone = CreateEventW(NULL, TRUE, FALSE, NULL);
        g_msgToggle = RegisterWindowMessageW(TOGGLE_MSG_NAME);
        g_msgUnload = RegisterWindowMessageW(UNLOAD_MSG_NAME);
        BcLog(L"[DLL] DLL_PROCESS_ATTACH v2 (no-1004)");
        g_hWorkerThread = CreateThread(NULL, 0, InitWorkerProc, NULL, 0, NULL);
        if (!g_hWorkerThread) BcLog(L"[DLL] 创建工作线程失败 err=%lu", GetLastError());
        break;
    }
    case DLL_PROCESS_DETACH: {
        if (lpReserved != NULL) break;   // 进程退出：不做清理
        BcLog(L"[DLL] DLL_PROCESS_DETACH");
        InterlockedExchange(&g_detaching, 1);
        InterlockedExchange(&g_running, 0);
        if (g_hStopEvent) SetEvent(g_hStopEvent);
        if (g_hWorkerThread) {
            if (g_hWorkerDone) WaitForSingleObject(g_hWorkerDone, 2000);
            CloseHandle(g_hWorkerThread);
            g_hWorkerThread = NULL;
        }
        if (InterlockedExchange(&g_hooksInstalled, 0) != 0)
            UninstallHooksInternal();
        if (g_hKbDone) { CloseHandle(g_hKbDone); g_hKbDone = NULL; }
        if (g_hWorkerDone) { CloseHandle(g_hWorkerDone); g_hWorkerDone = NULL; }
        if (g_hLoopDone) { CloseHandle(g_hLoopDone); g_hLoopDone = NULL; }
        if (g_hStopEvent) { CloseHandle(g_hStopEvent); g_hStopEvent = NULL; }
        g_hWindowThread = NULL;
        InterlockedExchange(&g_logReady, 0);
        DeleteCriticalSection(&g_logCs);
        DeleteCriticalSection(&g_cs);
        break;
    }
    default:
        break;
    }
    return TRUE;
}
