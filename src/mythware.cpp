// mythware.cpp — 极域进程控制、广播窗口化、黑屏退出
#include "globals.h"
#include <tlhelp32.h>

static constexpr LPCSTR sBdCst[2] = {"屏幕广播", " 窗口化屏幕"};

static DWORD FindMythwarePid() {
    DWORD id = GetProcessIDFromName(MythwareFilename);
    if (id) return id;
    static const char* altNames[] = {"StudentM.exe", "StudentMain64.exe", "Student.exe", "MasterHelper.exe", NULL};
    for (int i = 0; altNames[i]; i++) {
        id = GetProcessIDFromName(altNames[i]);
        if (id) return id;
    }
    return 0;
}

BOOL GetMythwarePasswordFromRegedit(char *str) {
    HKEY  retKey;
    BYTE  retKeyVal[MAX_PATH * 2] = {0};
    DWORD nSize = MAX_PATH * 2;
    LONG  ret = RegOpenKeyEx(HKEY_LOCAL_MACHINE,
                    "SOFTWARE\\TopDomain\\e-Learning Class\\Student",
                    0, KEY_QUERY_VALUE | KEY_WOW64_32KEY, &retKey);
    if (ret != ERROR_SUCCESS) return FALSE;
    ret = RegQueryValueExA(retKey, "knock1", NULL, NULL, (LPBYTE)retKeyVal, &nSize);
    RegCloseKey(retKey);
    if (ret != ERROR_SUCCESS) return FALSE;
    for (int i = 0; i < int(nSize); i += 4) {
        retKeyVal[i + 0] = (retKeyVal[i + 0] ^ 0x50 ^ 0x45);
        retKeyVal[i + 1] = (retKeyVal[i + 1] ^ 0x43 ^ 0x4c);
        retKeyVal[i + 2] = (retKeyVal[i + 2] ^ 0x4c ^ 0x43);
        retKeyVal[i + 3] = (retKeyVal[i + 3] ^ 0x45 ^ 0x50);
    }
    int sum = 0;
    for (int i = 0; i < int(nSize); i += 1) {
        if (retKeyVal[i + 1] == 0) {
            *(str + sum) = retKeyVal[i];
            sum++;
            if (retKeyVal[i] == 0) break;
        }
    }
    return TRUE;
}

BOOL CALLBACK EnumWindowsProc(HWND hwnd, LPARAM lParam) {
    MW_INFO* info = (MW_INFO*)lParam; DWORD pid;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != info->pid) return TRUE;
    HWND hOwner = GetWindow(hwnd, GW_OWNER);
    LONG l = GetWindowLong(hwnd, GWL_EXSTYLE);
    if ((!hOwner || !IsWindowVisible(hOwner) || (l & WS_EX_APPWINDOW))
        && (l & WS_EX_TOOLWINDOW) == 0 && IsHungAppWindow(hwnd))
        info->bNotResponding = true;
    char szClass[5];
    if (GetClassName(hwnd, szClass, 5) && _stricmp(szClass, "Afx:") == 0) {
        int nLength = GetWindowTextLength(hwnd);
        char szName[nLength + 2];
        GetWindowText(hwnd, szName, nLength + 1);
        // 窗口标题来自 GetWindowTextA（ACP 字节），字面量必须同样转成 ACP 才能比较
        std::string sFull = AS(sBdCst[0]), sTail = AS(sBdCst[1]);
        // nLength 不足 sTail 长度时回退会算出负偏移越界读，必须先判长度
        if (_stricmp(szName, sFull.c_str()) == 0 ||
            (nLength >= (int)sTail.size() &&
             _stricmp(szName + nLength - sTail.size(), sTail.c_str()) == 0)) {
            info->hwndOfBoardcast = hwnd;
            return FALSE;
        }
    }
    return TRUE;
}

std::string GetRunLevelString() {
    switch (eLevel) {
        case RL_USER:   return AS("用户权限");
        case RL_ADMIN:  return AS("管理员权限");
        case RL_SYSTEM: return AS("系统权限");
        default:        return AS("权限未知");
    }
}

void UpdateMythwareStatus() {
    static DWORD s_lastPid   = (DWORD)-1;
    static int   s_lastState = -999;
    static bool  s_lastHung  = false;

    DWORD id = FindMythwarePid();
    bool  bHung = false;
    if (id == 0) {
        SendMessage(TxOut, SB_SETTEXT, 1, LPARAM(UA("极域未运行")));
        mwSts = 2;
        SetWindowText(BtKmw, UA("恢复极域"));
    } else {
        MW_INFO info = {}; info.pid = id;
        BOOL bWindowing = FALSE;
        EnumWindows(EnumWindowsProc, LPARAM(&info));
        hBdCst = info.hwndOfBoardcast;
        if (hBdCst) {
            LONG lStyle = GetWindowLong(hBdCst, GWL_STYLE);
            if (lStyle & WS_SYSMENU) bWindowing = TRUE;
        }
        EnableWindow(GetDlgItem(hwnd, 1014), hBdCst ? TRUE : FALSE);
        SetDlgItemText(hwnd, 1014, bWindowing ? UA("广播全屏化") : UA("广播窗口化"));
        mwSts = GetProcessState(id);
        bHung = info.bNotResponding;
        std::string show;
        if (mwSts == -1)                   show = AS("极域状态未知");
        else if (mwSts == 0 && !info.bNotResponding) show = AS("极域运行中");
        else if (mwSts == 0 && info.bNotResponding)  show = AS("极域无响应");
        else if (mwSts == 1)               show = AS("极域已挂起");
        // 读取极域版本号
        char mwVer[32] = "";
        HKEY hkVer;
        if (RegOpenKeyEx(HKEY_LOCAL_MACHINE,
                "SOFTWARE\\TopDomain\\e-Learning Class Standard\\1.00",
                0, KEY_QUERY_VALUE | KEY_WOW64_32KEY, &hkVer) == ERROR_SUCCESS) {
            DWORD sz = sizeof(mwVer);
            RegQueryValueEx(hkVer, "Version", NULL, NULL, (LPBYTE)mwVer, &sz);
            RegCloseKey(hkVer);
            mwVer[sizeof(mwVer) - 1] = 0;
        }
        char buf[192];
        if (mwVer[0])
            sprintf(buf, "%s[PID:%d] v%s", show.c_str(), int(id), mwVer);
        else
            sprintf(buf, "%s[PID:%d]", show.c_str(), int(id));
        SendMessage(TxOut, SB_SETTEXT, 1, LPARAM(buf));
        SetWindowText(BtKmw, UA("杀掉极域"));
    }

    if (id != s_lastPid || mwSts != s_lastState || bHung != s_lastHung) {
        LOG_INFO("Mythware status changed: pid=%lu state=%d hung=%d",
                 id, mwSts, (int)bHung);
        s_lastPid   = id;
        s_lastState = mwSts;
        s_lastHung  = bHung;
    }
}

// ─────────────────────────────────────────────────────────────
// 广播窗口 窗口化/全屏化：不再模拟点击极域自带的 1004 按钮
//   1) 首选：向广播窗口发送注册消息 BroadcastCtrl.Toggle，由已注入的
//      BroadcastCtrl.dll 在窗口所属 UI 线程内自主切换（改样式 + 等比缩放内容子窗口）；
//   2) 兜底：DLL 未注入时，由工具包自己改窗口样式并等比缩放直接子窗口。
// ─────────────────────────────────────────────────────────────
#define BC_MAX_CHILD   48
struct BC_CHILD_ITEM {
    HWND  h;
    float fx, fy, fw, fh;   // 相对顶层客户区的归一化矩形
    int   origW, origH;     // 采集时像素尺寸（非主内容保持原像素，不拉伸）
    float aspect;
    BOOL  major;            // 直接子窗口且面积 >= 客户区 35%
};
struct BC_LAYOUT {
    BC_CHILD_ITEM items[BC_MAX_CHILD];
    int  count;
    int  cw, ch;
    bool valid;
};

static HWND g_bcTopForEnum = NULL;

// EnumChildWindows 会枚举所有后代；这里只收集顶层窗口的直接子窗口
static BOOL CALLBACK BcCollectDirectProc(HWND h, LPARAM lParam) {
    BC_LAYOUT* L = (BC_LAYOUT*)lParam;
    if (!g_bcTopForEnum || GetParent(h) != g_bcTopForEnum) return TRUE;
    if (L->count >= BC_MAX_CHILD) return FALSE;
    if (L->cw < 1 || L->ch < 1) return TRUE;
    POINT org = { 0, 0 };
    ClientToScreen(g_bcTopForEnum, &org);
    RECT r;
    if (!GetWindowRect(h, &r)) return TRUE;
    int x = r.left - org.x, y = r.top - org.y;
    int w = r.right - r.left, hh = r.bottom - r.top;
    if (w < 1) w = 1;
    if (hh < 1) hh = 1;
    BC_CHILD_ITEM& it = L->items[L->count++];
    it.h = h;
    it.fx = (float)x / (float)L->cw;
    it.fy = (float)y / (float)L->ch;
    it.fw = (float)w / (float)L->cw;
    it.fh = (float)hh / (float)L->ch;
    it.origW = w;
    it.origH = hh;
    it.aspect = (float)w / (float)hh;
    double area = (double)w * (double)hh;
    it.major = (area >= (double)L->cw * (double)L->ch * 0.35) ? TRUE : FALSE;
    return TRUE;
}

static void BcLayoutCapture(HWND top, BC_LAYOUT* L) {
    memset(L, 0, sizeof(*L));
    RECT cr;
    if (!top || !IsWindow(top) || !GetClientRect(top, &cr)) return;
    L->cw = cr.right > 0 ? cr.right : 1;
    L->ch = cr.bottom > 0 ? cr.bottom : 1;
    g_bcTopForEnum = top;
    EnumChildWindows(top, BcCollectDirectProc, (LPARAM)L);
    g_bcTopForEnum = NULL;
    L->valid = L->count > 0;
}

static void BcLayoutApply(HWND top, const BC_LAYOUT* L) {
    if (!top || !IsWindow(top) || !L || L->count <= 0) return;
    RECT cr;
    if (!GetClientRect(top, &cr)) return;
    int cw = cr.right, ch = cr.bottom;
    if (cw < 1 || ch < 1) return;
    for (int i = 0; i < L->count; i++) {
        const BC_CHILD_ITEM& it = L->items[i];
        if (!it.h || !IsWindow(it.h)) continue;
        float bx = it.fx * cw, by = it.fy * ch, bw = it.fw * cw, bh = it.fh * ch;
        if (bw < 1.0f) bw = 1.0f;
        if (bh < 1.0f) bh = 1.0f;
        int x, y, w, hh;
        if (it.major) {
            // 主内容保比例适配到归一化框内并居中，避免拉伸变形/显示不全
            if (it.aspect > 0.01f && bw / bh > it.aspect) {
                hh = (int)(bh + 0.5f);
                w = (int)(hh * it.aspect + 0.5f);
            } else {
                w = (int)(bw + 0.5f);
                hh = (int)(w / it.aspect + 0.5f);
            }
            if (w > (int)bw + 1) w = (int)bw;
            if (hh > (int)bh + 1) hh = (int)bh;
            x = (int)(bx + (bw - w) / 2.0f + 0.5f);
            y = (int)(by + (bh - hh) / 2.0f + 0.5f);
        } else {
            w = it.origW;
            hh = it.origH;
            x = (int)(bx + (bw - w) / 2.0f + 0.5f);
            y = (int)(by + (bh - hh) / 2.0f + 0.5f);
        }
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        SetWindowPos(it.h, NULL, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

// ─────────────────────────────────────────────────────────────
// 广播窗口 窗口化/全屏化：
//   1) 首选：向广播窗口发送注册消息 BroadcastCtrl.Toggle，由已注入的
//      BroadcastCtrl.dll 在窗口所属 UI 线程内自主切换（改样式 + 等比缩放内容子窗口 + 防回弹）；
//   2) 兜底（仅手动触发）：DLL 未注入/未接管时，恢复原版内置逻辑——
//      向广播窗口 PostMessage WM_COMMAND 1004，模拟点击极域自带的“全屏/还原”按钮。
//      注意：1004 兜底只在本按钮被点击时执行，不做任何“检测到广播窗口就自动发消息”
//      的自动启用（避免与 DLL 接管互相打架）。
//   联动：两条路线共享同一个“真实窗口状态”——DLL 的 Toggle 按屏幕矩形判定当前态再翻转，
//   且 DLL 内部拦截 1004 原生切换后立即同步状态并补做内容等比适配，谁先动了窗口都不会错位。
// ─────────────────────────────────────────────────────────────
void ToggleBroadcastWindow() {
    if (!hBdCst || !IsWindow(hBdCst)) UpdateMythwareStatus();
    LOG_INFO("ToggleBroadcastWindow: hBdCst=%p", hBdCst);
    if (!hBdCst || !IsWindow(hBdCst)) { SetStatusText(UA("未找到广播窗口")); return; }

    // 交给已注入的 BroadcastCtrl.dll（同进程注册消息；返回值 1=窗口化 2=全屏，0=未接管）
    static UINT s_msgToggle = RegisterWindowMessageA("BroadcastCtrl.Toggle");
    DWORD_PTR result = 0;
    if (s_msgToggle &&
        SendMessageTimeoutA(hBdCst, s_msgToggle, 0, 0,
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 800, &result) &&
        (result == 1 || result == 2)) {
        LOG_INFO("ToggleBroadcastWindow: DLL handled -> %s", result == 1 ? "windowed" : "fullscreen");
        SetStatusText(result == 1 ? UA("窗口化完成") : UA("全屏化完成"));
        return;
    }

    // DLL 未注入 / 尚未接管：回退原版 1004 按钮（手动兜底，不自动触发）
    LOG_WARN("ToggleBroadcastWindow: BroadcastCtrl.dll not handling (result=%llu) -> fallback WM_COMMAND 1004",
             (unsigned long long)result);
    LONG lStyle = GetWindowLong(hBdCst, GWL_STYLE);
    BOOL bWindowing = lStyle & (WS_CAPTION | WS_SIZEBOX);
    PostMessage(hBdCst, WM_COMMAND, MAKEWPARAM(1004, BM_CLICK), 0);
    SetStatusText(bWindowing ? UA("全屏化完成（1004 兜底）") : UA("窗口化完成（1004 兜底）"));
}

void ControlMythware(BOOL kill) {
    LOG_INFO("ControlMythware kill=%d mwSts=%d MythwareFilename=%s", kill, mwSts, MythwareFilename);
    if (mwSts != 2) {
        DWORD pid = FindMythwarePid();
        LOG_INFO("ControlMythware: pid=%lu", pid);
        // 同时杀掉守护进程防止自启
        KillProcess(GetProcessIDFromName("MasterHelper.exe"), KILL_FORCE);
        KillProcess(GetProcessIDFromName("GATESRV.exe"), KILL_FORCE);
        Sleep(50);
        if (pid && KillProcess(pid, KILL_FORCE)) {
            SetStatusText(UA("执行成功"));
            Sleep(100);
            UpdateMythwareStatus();
        } else { ge; SetStatusText(UA("执行失败")); }
    } else {
        HKEY retKey = NULL; char szPath[MAX_PATH * 2] = {};
        LONG ret = RegOpenKeyEx(HKEY_LOCAL_MACHINE,
                      "SOFTWARE\\TopDomain\\e-Learning Class Standard\\1.00",
                      0, KEY_QUERY_VALUE | KEY_WOW64_32KEY, &retKey);
        // 打开失败时 retKey 不可用，不能再 RegCloseKey
        if (ret != ERROR_SUCCESS) { ge; SetStatusText(UA("获取路径失败")); return; }
        DWORD dataLong = MAX_PATH * 2, type = REG_SZ;
        ret = RegQueryValueEx(retKey, "TargetDirectory", 0, &type, LPBYTE(szPath), &dataLong);
        RegCloseKey(retKey);
        if (ret != ERROR_SUCCESS) { ge; SetStatusText(UA("获取路径失败")); return; }
        HWND hwndShell = FindWindow("Shell_TrayWnd", NULL); DWORD pid;
        GetWindowThreadProcessId(hwndShell, &pid);
        HANDLE handle = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
        if (!handle) { SetStatusText(UA("无法获取桌面进程")); return; }
        HANDLE token;
        OpenProcessToken(handle, TOKEN_DUPLICATE, &token);
        DuplicateTokenEx(token, MAXIMUM_ALLOWED, NULL, SecurityIdentification, TokenPrimary, &token);
        STARTUPINFO si = {}; PROCESS_INFORMATION pi = {};
        si.cb = sizeof(STARTUPINFO);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOW;
        BOOL bResult = CreateProcessAsUser(token, strcat(szPath, MythwareFilename),
                            NULL, NULL, NULL, FALSE,
                            CREATE_NEW_PROCESS_GROUP | NORMAL_PRIORITY_CLASS,
                            NULL, NULL, &si, &pi);
        if (bResult) {
            SetStatusText(UA("启动成功"));
            CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
            Sleep(100); UpdateMythwareStatus();
        }
        else { ge; SetStatusText(UA("启动失败")); }
        CloseHandle(handle); CloseHandle(token);
    }
}

// ─────────────────────────────────────────────────────────────
// 黑屏窗口化（对齐广播窗口控制）
//   自动退出黑屏不再隐藏/关闭黑屏窗口，而是把它改造成带标题栏按钮的普通窗口：
//   WS_OVERLAPPEDWINDOW（最小化/最大化/关闭/拖动/缩放）+ 非全屏 + 非置顶；
//   Esc 在"全屏置顶 <-> 窗口化非置顶"之间切换（由低级键盘钩子吞掉 Esc 并处理，
//   避免黑屏窗口自己收到 Esc 直接退出）；应用强行恢复全屏/置顶时持续压回。
// ─────────────────────────────────────────────────────────────
static const wchar_t* kBlackProp = L"SealBlackWindowed";
static const LONG kBlackRequiredStyle =
    WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME;

struct BLACK_WIN {
    HWND hwnd;
    bool fullscreen;     // 用户按 Esc 主动切回了全屏置顶
    bool manual;         // 来自悬浮窗“退出黑屏”（不受自动开关影响，持续维持）
    LONG savedStyle;
    LONG savedExStyle;
    RECT normalRect;     // 用户窗口化时的位置/大小（记住拖动缩放后的结果）
    bool rectValid;
    BC_LAYOUT layout;    // 接管时（全屏态）采集的内容子窗口归一化布局
    int lastCw, lastCh;  // 上次应用布局时的客户区尺寸，尺寸变化时重新等比适配
};

static BLACK_WIN g_blackWins[4];
static int       g_blackCount = 0;
static HHOOK     g_hBlackKbHook = NULL;
static bool      g_blackEscDown = false;
static bool      g_autoBlackEnabled = false;

static int FindBlackSlot(HWND h) {
    for (int i = 0; i < g_blackCount; i++)
        if (g_blackWins[i].hwnd == h) return i;
    return -1;
}

static void RemoveBlackSlot(int i) {
    if (i < 0 || i >= g_blackCount) return;
    g_blackWins[i] = g_blackWins[g_blackCount - 1];
    g_blackCount--;
}

static void SaveBlackWindowedState(int i) {
    BLACK_WIN& b = g_blackWins[i];
    if (!IsWindow(b.hwnd)) return;
    if (!GetPropW(b.hwnd, kBlackProp)) {
        b.savedStyle = GetWindowLongW(b.hwnd, GWL_STYLE);
        b.savedExStyle = GetWindowLongW(b.hwnd, GWL_EXSTYLE);
        SetPropW(b.hwnd, kBlackProp, (HANDLE)1);
    }
}

static void ApplyBlackWindowed(int i, bool resetPos) {
    if (i < 0 || i >= g_blackCount) return;
    BLACK_WIN& b = g_blackWins[i];
    HWND h = b.hwnd;
    if (!h || !IsWindow(h)) return;
    SaveBlackWindowedState(i);

    LONG keep = b.savedStyle & (WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
    LONG style = keep | WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    LONG ex = (b.savedExStyle & ~(WS_EX_TOPMOST | WS_EX_TOOLWINDOW)) | WS_EX_APPWINDOW;
    SetWindowLongW(h, GWL_STYLE, style);
    SetWindowLongW(h, GWL_EXSTYLE, ex);

    RECT rc;
    if (!resetPos && b.rectValid) {
        rc = b.normalRect;
    } else {
        RECT wa = { 0, 0, 0, 0 };
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        int aw = wa.right - wa.left, ah = wa.bottom - wa.top;
        if (aw <= 0) aw = GetSystemMetrics(SM_CXSCREEN);
        if (ah <= 0) ah = GetSystemMetrics(SM_CYSCREEN);
        int w = aw - 80;  if (w > 1280) w = 1280; if (w < 480) w = aw;
        int hh = ah - 80; if (hh > 800) hh = 800;  if (hh < 360) hh = ah;
        rc.left = wa.left + (aw - w) / 2;
        rc.top = wa.top + (ah - hh) / 2;
        rc.right = rc.left + w;
        rc.bottom = rc.top + hh;
    }
    SetWindowPos(h, HWND_NOTOPMOST, rc.left, rc.top,
                 rc.right - rc.left, rc.bottom - rc.top,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    b.fullscreen = false;
    b.normalRect = rc;
    b.rectValid = true;
    // 内容子窗口随黑屏窗口尺寸等比适配（保比例居中，避免显示不全）
    if (b.layout.count > 0) BcLayoutApply(h, &b.layout);
    {
        RECT cr;
        if (GetClientRect(h, &cr)) { b.lastCw = cr.right; b.lastCh = cr.bottom; }
    }
    // 应用反复强推全屏时避免刷屏：窗口化尺寸变化才记日志
    static RECT s_lastLogRect = { 0, 0, 0, 0 };
    static HWND s_lastLogHwnd = NULL;
    if (s_lastLogHwnd != h || memcmp(&s_lastLogRect, &rc, sizeof(rc)) != 0) {
        s_lastLogHwnd = h;
        s_lastLogRect = rc;
        LOG_INFO("BlackScreen: windowed hwnd=%p rect=(%ld,%ld)-(%ld,%ld)",
                 h, rc.left, rc.top, rc.right, rc.bottom);
    }
}

static void ApplyBlackFullscreen(int i) {
    if (i < 0 || i >= g_blackCount) return;
    BLACK_WIN& b = g_blackWins[i];
    HWND h = b.hwnd;
    if (!h || !IsWindow(h)) return;
    SaveBlackWindowedState(i);
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);

    LONG keep = b.savedStyle & (WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
    LONG style = keep | WS_POPUP | WS_VISIBLE;
    LONG ex = b.savedExStyle | WS_EX_TOPMOST;
    SetWindowLongW(h, GWL_STYLE, style);
    SetWindowLongW(h, GWL_EXSTYLE, ex);
    SetWindowPos(h, HWND_TOPMOST, 0, 0,
                 GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    b.fullscreen = true;
    if (b.layout.count > 0) BcLayoutApply(h, &b.layout);
    {
        RECT cr;
        if (GetClientRect(h, &cr)) { b.lastCw = cr.right; b.lastCh = cr.bottom; }
    }
    LOG_INFO("BlackScreen: fullscreen+topmost hwnd=%p", h);
}

static bool IsBlackWindowedState(HWND h) {
    if (IsIconic(h)) return true;   // 最小化也是合法的窗口化状态，不要弹回来
    LONG style = GetWindowLongW(h, GWL_STYLE);
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if ((style & kBlackRequiredStyle) != kBlackRequiredStyle) return false;
    if (ex & WS_EX_TOPMOST) return false;
    if (!(style & WS_MAXIMIZE)) {
        RECT r;
        if (GetWindowRect(h, &r)) {
            int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
            if (r.right - r.left >= sw - 2 && r.bottom - r.top >= sh - 2) return false;
        }
    }
    return true;
}

struct FIND_BLACK_CTX {
    DWORD pid;
    HWND  found[4];
    int   count;
};

static BOOL CALLBACK EnumBlackCandidatesProc(HWND h, LPARAM lParam) {
    FIND_BLACK_CTX* ctx = (FIND_BLACK_CTX*)lParam;
    if (ctx->count >= 4) return FALSE;
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid != ctx->pid) return TRUE;
    if (FindBlackSlot(h) >= 0) return TRUE;
    if (GetPropW(h, L"HiddenMenuAdded")) return TRUE;   // 已由 BroadcastCtrl 接管
    LONG_PTR style = GetWindowLongPtrW(h, GWL_STYLE);
    if (style & WS_CHILD) return TRUE;
    if ((style & WS_CAPTION) == WS_CAPTION) return TRUE; // 已有标题栏，无需接管
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (!(ex & WS_EX_TOPMOST)) return TRUE;
    RECT r;
    if (!GetWindowRect(h, &r)) return TRUE;
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    if (r.right - r.left < sw - 8 || r.bottom - r.top < sh - 8) return TRUE;
    wchar_t title[64] = { 0 };
    GetWindowTextW(h, title, 63);
    // 广播窗口（含 1004 原生窗口化后的“窗口化屏幕”变体）归 BroadcastCtrl / 1004 路线管，
    // 绝不交给黑屏窗口化逻辑——否则广播/黑屏互相抢窗口（DLL 关闭时的冲突根因）
    if (wcsstr(title, L"屏幕广播") != NULL) return TRUE;
    if (wcsstr(title, L"窗口化屏幕") != NULL) return TRUE;
    ctx->found[ctx->count++] = h;
    return TRUE;
}

static int AdoptBlackWindow(HWND h, bool manual) {
    if (g_blackCount >= 4) return -1;
    int idx = g_blackCount++;
    BLACK_WIN& b = g_blackWins[idx];
    b.hwnd = h;
    b.fullscreen = false;
    b.manual = manual;
    b.savedStyle = GetWindowLongW(h, GWL_STYLE);
    b.savedExStyle = GetWindowLongW(h, GWL_EXSTYLE);
    b.rectValid = false;
    memset(&b.normalRect, 0, sizeof(b.normalRect));
    SetPropW(h, kBlackProp, (HANDLE)1);
    BcLayoutCapture(h, &b.layout);
    b.lastCw = b.layout.cw;
    b.lastCh = b.layout.ch;
    LOG_INFO("BlackScreen: adopt hwnd=%p manual=%d style=0x%08lX ex=0x%08lX children=%d",
             h, (int)manual, b.savedStyle, b.savedExStyle);
    return idx;
}

// 对一个已接管窗口做持续约束（只在被应用还原时才动手，不动用户的拖动/缩放/最小化）
static void EnforceBlackSlot(int i) {
    BLACK_WIN& b = g_blackWins[i];
    HWND h = b.hwnd;
    if (!IsWindow(h)) return;
    if (!g_autoBlackEnabled && !b.manual) return;
    if (b.fullscreen) return;
    if (!IsWindowVisible(h) || IsIconic(h)) return;

    LONG style = GetWindowLongW(h, GWL_STYLE);
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    bool styleOk = ((style & kBlackRequiredStyle) == kBlackRequiredStyle);
    bool topmost = (ex & WS_EX_TOPMOST) != 0;

    if (!styleOk) {
        ApplyBlackWindowed(i, false);
        return;
    }
    if (topmost) {
        // 只去掉置顶，不重置位置/大小
        SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    // 用户拖动缩放窗口后，内容子窗口跟随客户区尺寸重新等比适配
    if (b.layout.count > 0) {
        RECT cr;
        if (GetClientRect(h, &cr) && cr.right > 0 && cr.bottom > 0 &&
            (cr.right != b.lastCw || cr.bottom != b.lastCh)) {
            b.lastCw = cr.right;
            b.lastCh = cr.bottom;
            BcLayoutApply(h, &b.layout);
        }
    }

    if (!(style & WS_MAXIMIZE)) {
        RECT r;
        if (GetWindowRect(h, &r) && r.right > r.left && r.bottom > r.top) {
            int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
            bool fullRect = (r.right - r.left >= sw - 2 && r.bottom - r.top >= sh - 2);
            if (fullRect) {
                ApplyBlackWindowed(i, false);
                return;
            }
            if (!topmost) {   // 用户正常窗口状态：记住位置供下次还原
                b.normalRect = r;
                b.rectValid = true;
            }
        }
    }
}

void BlackScreenTick() {
    if (!g_autoBlackEnabled && g_blackCount == 0) return;

    // 1) 清理已销毁的窗口
    for (int i = 0; i < g_blackCount; ) {
        if (!IsWindow(g_blackWins[i].hwnd)) {
            LOG_INFO("BlackScreen: tracked window destroyed");
            RemoveBlackSlot(i);
            continue;
        }
        i++;
    }

    // 2) 自动模式：发现新的全屏置顶黑屏窗口并接管
    if (g_autoBlackEnabled) {
        DWORD pid = FindMythwarePid();
        if (pid) {
            FIND_BLACK_CTX ctx = { pid, { 0 }, 0 };
            EnumWindows(EnumBlackCandidatesProc, (LPARAM)&ctx);
            for (int k = 0; k < ctx.count; k++) {
                HWND h = ctx.found[k];
                if (FindBlackSlot(h) >= 0) continue;
                int idx = AdoptBlackWindow(h, false);
                if (idx >= 0) ApplyBlackWindowed(idx, true);
            }
        }
    }

    // 3) 持续压回应用的强行全屏/置顶
    for (int i = 0; i < g_blackCount; i++)
        EnforceBlackSlot(i);
}

// 主线程处理 Esc 切换（由低级键盘钩子 PostMessage 过来，避免在钩子里做窗口操作）
// 焦点在黑屏窗口上切它；焦点在别处（全局 Esc）切第一个跟踪的黑屏窗口
void BlackScreenToggleForeground() {
    int idx = -1;
    HWND fg = GetForegroundWindow();
    if (fg) {
        HWND root = GetAncestor(fg, GA_ROOT);
        if (root) idx = FindBlackSlot(root);
    }
    if (idx < 0 && g_blackCount > 0 && IsWindow(g_blackWins[0].hwnd)) idx = 0;
    if (idx < 0) return;
    if (g_blackWins[idx].fullscreen) {
        ApplyBlackWindowed(idx, false);
        if (TxOut) SetStatusText(UA("黑屏窗口：已切换为窗口化"));
    } else {
        ApplyBlackFullscreen(idx);
        if (TxOut) SetStatusText(UA("黑屏窗口：已切换为全屏置顶"));
    }
}

// Esc 切换由低级键盘钩子（真实按键）与 BroadcastCtrl DLL 的进程内黑屏保护配合完成：
// 黑屏窗口自身永远不会被应用改回全屏/置顶（BroadcastCtrl 拦截其进程内的 SetWindowLong/SetWindowPos），
// 按键 Esc 则在主线程切换到 全屏置顶 <-> 窗口化非置顶。
//
// 焦点互斥（避免同一次 Esc 双触发）：
//   焦点在广播窗口 → BroadcastCtrl 的 Esc 逻辑管（它会吞键），黑屏钩子不重复触发；
//   焦点在黑屏窗口 → 黑屏钩子管（吞键），BroadcastCtrl 也会按 SealBlackWindowed 属性让路；
//   焦点在别处     → 广播已由 DLL 接管且广播窗口存在时 DLL 全局切换（不吞键），
//                     否则由黑屏钩子全局切换第一个跟踪的黑屏窗口（不吞键）。

// BroadcastCtrl.dll 是否已注入极域进程（2s 缓存，Esc 按键时才查，开销可忽略）
static bool BroadcastCtrlLoadedInMythware() {
    static DWORD s_lastCheck = 0;
    static bool  s_cached = false;
    DWORD now = GetTickCount();
    if (s_lastCheck && now - s_lastCheck < 2000) return s_cached;
    s_lastCheck = now;
    s_cached = false;
    DWORD pid = FindMythwarePid();
    if (!pid) return false;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, pid);
    if (snap == INVALID_HANDLE_VALUE) return false;
    MODULEENTRY32W me = { sizeof(me) };
    if (Module32FirstW(snap, &me)) {
        do {
            wchar_t low[MAX_MODULE_NAME32 + 1];
            int i = 0;
            for (; me.szModule[i] && i < MAX_MODULE_NAME32; i++)
                low[i] = (me.szModule[i] >= L'A' && me.szModule[i] <= L'Z')
                             ? me.szModule[i] + 32 : me.szModule[i];
            low[i] = 0;
            if (wcsstr(low, L"broadcastctrl") != NULL) { s_cached = true; break; }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return s_cached;
}

static LRESULT CALLBACK BlackScreenKbProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
            const KBDLLHOOKSTRUCT* kb = (const KBDLLHOOKSTRUCT*)lParam;
            if (kb && kb->vkCode == VK_ESCAPE) {
                HWND fg = GetForegroundWindow();
                HWND root = fg ? GetAncestor(fg, GA_ROOT) : NULL;
                if (root && FindBlackSlot(root) >= 0) {
                    if (!g_blackEscDown) {
                        g_blackEscDown = true;
                        if (hwnd && IsWindow(hwnd))
                            PostMessageW(hwnd, WM_APP_BLACK_ESC, 0, 0);
                    }
                    return 1;   // 吞掉 Esc，避免黑屏窗口自己收到后直接退出
                }
                // 全局 Esc：焦点不在黑屏窗口上也能切换（不吞键，当前焦点程序照常收到 Esc）
                bool broadcastOwns = (root && GetPropW(root, L"HiddenMenuAdded")) ||
                                     (BroadcastCtrlLoadedInMythware() && hBdCst && IsWindow(hBdCst));
                if (!broadcastOwns && g_blackCount > 0 && IsWindow(g_blackWins[0].hwnd)) {
                    if (!g_blackEscDown) {
                        g_blackEscDown = true;
                        if (hwnd && IsWindow(hwnd))
                            PostMessageW(hwnd, WM_APP_BLACK_ESC, 0, 0);
                    }
                    // 不 return 1：让 Esc 继续传给焦点窗口
                }
            }
        } else if (wParam == WM_KEYUP || wParam == WM_SYSKEYUP) {
            const KBDLLHOOKSTRUCT* kb = (const KBDLLHOOKSTRUCT*)lParam;
            if (kb && kb->vkCode == VK_ESCAPE) g_blackEscDown = false;
        }
    }
    return CallNextHookEx(g_hBlackKbHook, nCode, wParam, lParam);
}

void InstallBlackScreenHook() {
    if (!g_hBlackKbHook) {
        g_hBlackKbHook = SetWindowsHookExW(WH_KEYBOARD_LL, BlackScreenKbProc,
                                           GetModuleHandleW(NULL), 0);
        if (!g_hBlackKbHook)
            LOG_WARN("InstallBlackScreenHook failed err=%lu", GetLastError());
        else
            LOG_INFO("BlackScreen keyboard hook installed");
    }
}

void UninstallBlackScreenHook() {
    if (g_hBlackKbHook) {
        UnhookWindowsHookEx(g_hBlackKbHook);
        g_hBlackKbHook = NULL;
    }
    // 退出前移除黑屏窗口属性，BroadcastCtrl 的进程内保护随之失效，应用可恢复正常行为
    for (int i = 0; i < g_blackCount; i++) {
        HWND h = g_blackWins[i].hwnd;
        if (h && IsWindow(h)) RemovePropW(h, kBlackProp);
    }
}

void BlackScreenSetAutoEnabled(bool on) {
    if (g_autoBlackEnabled == on) return;
    g_autoBlackEnabled = on;
    LOG_INFO("BlackScreen auto windowify %s", on ? "enabled" : "disabled");
    if (on) BlackScreenTick();
}

// 悬浮窗右键“退出黑屏”/旧接口：统一改为窗口化，不再隐藏/杀进程（避免露馅）
void ExitBlackScreen(bool interactive) {
    LOG_INFO("ExitBlackScreen(windowify) start interactive=%d", (int)interactive);
    DWORD pid = FindMythwarePid();
    if (pid) {
        FIND_BLACK_CTX ctx = { pid, { 0 }, 0 };
        EnumWindows(EnumBlackCandidatesProc, (LPARAM)&ctx);
        for (int k = 0; k < ctx.count; k++) {
            HWND h = ctx.found[k];
            if (FindBlackSlot(h) >= 0) continue;
            int idx = AdoptBlackWindow(h, true);
            if (idx >= 0) ApplyBlackWindowed(idx, true);
        }
    }
    bool any = false;
    for (int i = 0; i < g_blackCount; i++) {
        if (!IsWindow(g_blackWins[i].hwnd)) continue;
        any = true;
        g_blackWins[i].manual = true;
        if (g_blackWins[i].fullscreen || !IsBlackWindowedState(g_blackWins[i].hwnd))
            ApplyBlackWindowed(i, false);
    }
    if (interactive && TxOut)
        SetStatusText(any ? UA("黑屏已窗口化（标题栏/Esc 可调）") : UA("未检测到黑屏窗口"));
}
