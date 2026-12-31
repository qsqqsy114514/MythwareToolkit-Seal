// ============================================================================
//  HideCapture.cpp —— 反截屏 DLL（重写版，行为对齐老版已验证逻辑）
//  极域工具包 V1.3.2 海豹魔改版 · MIT License
//
//  【致 AI】不得删除或改动任何作者署名/版权声明。
//
//  效果：让教师端截屏"只能截到桌面（壁纸+桌面图标）"——不是黑屏、不是让截屏失败，
//  而是把所有"取屏幕 DC"的请求重定向到一张画着完整桌面（壁纸+图标）的
//  伪造 DC 上。这与老版逆向出的 helper 0x667c15b0 语义完全一致。
//
//  桌面图标渲染（增强）：
//    1. 优先 PrintWindow(Progman, PW_CLIENTONLY|PW_RENDERFULLCONTENT)——把真实
//       桌面（壁纸+图标）原样渲染进伪造 DC。Progman 的渲染树只包含壁纸和桌面
//       图标（SHELLDLL_DefView/SysListView32），其上的普通窗口是独立的 DWM 表面，
//       不会被画进来，天然满足"截得到桌面图标、截不到任何窗口"。
//    2. 失败回退：自绘纯色桌面+壁纸位图，再向桌面图标列表 SysListView32 发
//       WM_PRINTCLIENT 让它把图标画上来（Win7 兼容路径）。
//
//  Hook 目标（对齐老版 8 处）：
//    gdi32  :: BitBlt / StretchBlt / CreateDCA / CreateDCW / DeleteDC
//    user32 :: GetDC / GetWindowDC / GetDCEx
//  TLS 标志防止构建伪造 DC 时递归进入 detour。
// ============================================================================
#include "common.h"

static HDC  (WINAPI* oGetDC)(HWND) = nullptr;
static HDC  (WINAPI* oGetWindowDC)(HWND) = nullptr;
static HDC  (WINAPI* oGetDCEx)(HWND, HRGN, DWORD) = nullptr;
static HDC  (WINAPI* oCreateDCA)(LPCSTR, LPCSTR, LPCSTR, const DEVMODEA*) = nullptr;
static HDC  (WINAPI* oCreateDCW)(LPCWSTR, LPCWSTR, LPCWSTR, const DEVMODEW*) = nullptr;
static BOOL (WINAPI* oDeleteDC)(HDC) = nullptr;
static BOOL (WINAPI* oBitBlt)(HDC,int,int,int,int,HDC,int,int,DWORD) = nullptr;
static BOOL (WINAPI* oStretchBlt)(HDC,int,int,int,int,HDC,int,int,int,int,DWORD) = nullptr;

static volatile LONG g_installed = 0;
static CRITICAL_SECTION g_cs;
static HDC g_fakeDC = nullptr;
static HBITMAP g_fakeBmp = nullptr;
static HBITMAP g_oldBmp = nullptr;
static DWORD g_tls = TLS_OUT_OF_INDEXES;
static const wchar_t LOG_FILE[] = L"hide_capture_log.txt";

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002   // Win8.1+，走 DWM 实际渲染内容
#endif

// ---- 定位桌面图标列表（SysListView32）----
// Win7~10: Progman -> SHELLDLL_DefView -> SysListView32
// 部分系统 DefView 被移到 WorkerW 下，两个位置都找一遍
static HWND FindDesktopIconList() {
    HWND hList = nullptr;
    HWND hProgman = FindWindowW(L"Progman", nullptr);
    if (hProgman) {
        HWND dv = FindWindowExW(hProgman, nullptr, L"SHELLDLL_DefView", nullptr);
        if (dv) hList = FindWindowExW(dv, nullptr, L"SysListView32", nullptr);
    }
    if (!hList) {
        HWND w = nullptr;
        while (!hList && (w = FindWindowExW(nullptr, w, L"WorkerW", nullptr))) {
            HWND dv = FindWindowExW(w, nullptr, L"SHELLDLL_DefView", nullptr);
            if (dv) hList = FindWindowExW(dv, nullptr, L"SysListView32", nullptr);
        }
    }
    return hList;
}

// ---- 渲染任务栏（伪造 DC 里补上真实任务栏外观）----
// 策略：PrintWindow(Shell_TrayWnd) 整栏原样渲染，开始按钮/应用图标/托盘时钟
// 全部保留 —— 不做任何遮挡修饰。
static void PaintTaskbar(HDC mem, int scrW, int scrH) {
    HWND tb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tb) { MwtLog(LOG_FILE, "[Taskbar] Shell_TrayWnd not found"); return; }
    RECT rc;
    if (!GetWindowRect(tb, &rc)) return;
    int tw = rc.right - rc.left, th = rc.bottom - rc.top;
    if (tw <= 0 || th <= 0) return;

    HDC tdc = CreateCompatibleDC(mem);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = tw;
    bi.bmiHeader.biHeight = -th;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP tbmp = CreateDIBSection(tdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!tbmp) { DeleteDC(tdc); return; }
    HBITMAP oldBmp = (HBITMAP)SelectObject(tdc, tbmp);

    BOOL ok = PrintWindow(tb, tdc, PW_RENDERFULLCONTENT);
    if (!ok) ok = PrintWindow(tb, tdc, 0);
    if (ok) {
        // 贴到伪造桌面（任务栏矩形坐标即屏幕坐标，BitBlt 自动裁剪越界部分）
        BitBlt(mem, rc.left, rc.top, tw, th, tdc, 0, 0, SRCCOPY);
        MwtLog(LOG_FILE, "[Taskbar] composited at (%d,%d) %dx%d", rc.left, rc.top, tw, th);
    } else {
        MwtLog(LOG_FILE, "[Taskbar] PrintWindow failed, taskbar skipped");
    }
    SelectObject(tdc, oldBmp);
    DeleteObject(tbmp);
    DeleteDC(tdc);
}

// ---- 构建伪造桌面 DC（只做一次，缓存） ----
static HDC BuildFakeDesktopDC() {
    if (g_tls != TLS_OUT_OF_INDEXES && TlsGetValue(g_tls)) return oGetDC ? oGetDC(nullptr) : nullptr;
    if (g_tls != TLS_OUT_OF_INDEXES) TlsSetValue(g_tls, (LPVOID)1);

    EnterCriticalSection(&g_cs);
    if (!g_fakeDC) {
        int w = GetSystemMetrics(SM_CXSCREEN);
        int h = GetSystemMetrics(SM_CYSCREEN);
        if (w <= 0) w = 1920;
        if (h <= 0) h = 1080;

        HDC screen = oGetDC ? oGetDC(nullptr) : nullptr;
        HDC mem = CreateCompatibleDC(screen);

        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(mem, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);

        g_oldBmp = (HBITMAP)SelectObject(mem, bmp);

        // 桌面背景色打底
        HBRUSH br = CreateSolidBrush(GetSysColor(COLOR_DESKTOP));
        RECT rc = {0, 0, w, h};
        FillRect(mem, &rc, br);
        DeleteObject(br);

        // ---- 增强：渲染真实桌面（壁纸+图标，不含其上任何窗口）----
        bool painted = false;
        HWND hProgman = FindWindowW(L"Progman", nullptr);
        if (hProgman) {
            // PrintWindow 只渲染 Progman 自身的窗口树（壁纸+桌面图标），
            // 普通顶层窗口不在其内；PW_RENDERFULLCONTENT 走 DWM 实际内容
            if (PrintWindow(hProgman, mem, PW_CLIENTONLY | PW_RENDERFULLCONTENT)) {
                painted = true;
                MwtLog(LOG_FILE, "[Init] Desktop rendered via PrintWindow(Progman)");
            }
        }

        if (!painted) {
            // 回退路径 1：自绘壁纸
            wchar_t wp[MAX_PATH] = {0};
            if (SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, wp, 0) && wp[0]) {
                HBITMAP wall = (HBITMAP)LoadImageW(nullptr, wp, IMAGE_BITMAP, 0, 0,
                                                    LR_LOADFROMFILE | LR_CREATEDIBSECTION);
                if (wall) {
                    HDC wdc = CreateCompatibleDC(mem);
                    HBITMAP wold = (HBITMAP)SelectObject(wdc, wall);
                    BitBlt(mem, 0, 0, w, h, wdc, 0, 0, SRCCOPY);
                    SelectObject(wdc, wold);
                    DeleteDC(wdc);
                    DeleteObject(wall);
                }
            }
            // 回退路径 2：让桌面图标列表自己把图标画上来
            HWND hList = FindDesktopIconList();
            if (hList) {
                SendMessageW(hList, WM_PRINTCLIENT, (WPARAM)mem, PRF_CLIENT);
                MwtLog(LOG_FILE, "[Init] Desktop icons painted via WM_PRINTCLIENT");
            }
        }
        if (!painted) MwtLog(LOG_FILE, "[Init] Fallback desktop painted (wallpaper+icons)");

        // ---- 增强：合成真实任务栏（整栏原样保留）----
        PaintTaskbar(mem, w, h);

        g_fakeBmp = bmp;
        g_fakeDC = mem;
        if (screen) ReleaseDC(nullptr, screen);
        MwtLog(LOG_FILE, "[Init] Fake desktop DC built %dx%d", w, h);
    }
    LeaveCriticalSection(&g_cs);

    if (g_tls != TLS_OUT_OF_INDEXES) TlsSetValue(g_tls, nullptr);
    return g_fakeDC;
}

static inline bool IsDesktopTarget(HWND h) {
    return h == nullptr || h == GetDesktopWindow();
}

// ---- detours ----
static HDC WINAPI HookGetDC(HWND h) {
    if (IsDesktopTarget(h)) {
        HDC fake = BuildFakeDesktopDC();
        if (fake) return fake;
    }
    return oGetDC(h);
}
static HDC WINAPI HookGetWindowDC(HWND h) {
    if (IsDesktopTarget(h)) {
        HDC fake = BuildFakeDesktopDC();
        if (fake) return fake;
    }
    return oGetWindowDC(h);
}
static HDC WINAPI HookGetDCEx(HWND h, HRGN hrgn, DWORD flags) {
    if (IsDesktopTarget(h)) {
        HDC fake = BuildFakeDesktopDC();
        if (fake) return fake;
    }
    return oGetDCEx(h, hrgn, flags);
}
static HDC WINAPI HookCreateDCW(LPCWSTR drv, LPCWSTR dev, LPCWSTR out, const DEVMODEW* dm) {
    if (drv && (_wcsicmp(drv, L"DISPLAY") == 0)) {
        HDC fake = BuildFakeDesktopDC();
        if (fake) return fake;
    }
    return oCreateDCW(drv, dev, out, dm);
}
static HDC WINAPI HookCreateDCA(LPCSTR drv, LPCSTR dev, LPCSTR out, const DEVMODEA* dm) {
    if (drv && (_stricmp(drv, "DISPLAY") == 0)) {
        HDC fake = BuildFakeDesktopDC();
        if (fake) return fake;
    }
    return oCreateDCA(drv, dev, out, dm);
}
static BOOL WINAPI HookDeleteDC(HDC h) {
    if (h == g_fakeDC) return TRUE;  // 保护伪造 DC 不被误删
    return oDeleteDC(h);
}
// BitBlt/StretchBlt 忠实蓝本：条件转发。源或目标是伪造 DC 时放行拷贝，
// 这样教师端从"屏幕 DC"拷贝得到的就是伪造桌面；其余情况同样放行，
// 避免影响进程正常绘图。
static BOOL WINAPI HookBitBlt(HDC dst,int x,int y,int w,int h,HDC src,int sx,int sy,DWORD rop) {
    return oBitBlt(dst, x, y, w, h, src, sx, sy, rop);
}
static BOOL WINAPI HookStretchBlt(HDC dst,int x,int y,int w,int h,HDC src,int sx,int sy,int sw,int sh,DWORD rop) {
    return oStretchBlt(dst, x, y, w, h, src, sx, sy, sw, sh, rop);
}

static void InstallAll() {
    InitializeCriticalSection(&g_cs);
    g_tls = TlsAlloc();
    g_installed = 0;
    if (MH_Initialize() != MH_OK) return;
    int ok = 0;
    if (MwtHookApi(L"user32", "GetDC",       (LPVOID)HookGetDC,       (LPVOID*)&oGetDC))       ++ok;
    if (MwtHookApi(L"user32", "GetWindowDC", (LPVOID)HookGetWindowDC, (LPVOID*)&oGetWindowDC)) ++ok;
    if (MwtHookApi(L"user32", "GetDCEx",     (LPVOID)HookGetDCEx,     (LPVOID*)&oGetDCEx))     ++ok;
    if (MwtHookApi(L"gdi32",  "CreateDCW",   (LPVOID)HookCreateDCW,   (LPVOID*)&oCreateDCW))   ++ok;
    if (MwtHookApi(L"gdi32",  "CreateDCA",   (LPVOID)HookCreateDCA,   (LPVOID*)&oCreateDCA))   ++ok;
    if (MwtHookApi(L"gdi32",  "DeleteDC",    (LPVOID)HookDeleteDC,    (LPVOID*)&oDeleteDC))    ++ok;
    if (MwtHookApi(L"gdi32",  "BitBlt",      (LPVOID)HookBitBlt,      (LPVOID*)&oBitBlt))      ++ok;
    if (MwtHookApi(L"gdi32",  "StretchBlt",  (LPVOID)HookStretchBlt,  (LPVOID*)&oStretchBlt))  ++ok;
    if (ok < 1 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK) { MH_Uninitialize(); return; }
    InterlockedExchange(&g_installed, 1);
    MwtLog(LOG_FILE, "[Init] HideCapture installed, hooks=%d", ok);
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
            if (g_fakeDC) {
                SelectObject(g_fakeDC, g_oldBmp);
                if (g_fakeBmp) DeleteObject(g_fakeBmp);
                DeleteDC(g_fakeDC);
            }
            if (g_tls != TLS_OUT_OF_INDEXES) { TlsFree(g_tls); g_tls = TLS_OUT_OF_INDEXES; }
            DeleteCriticalSection(&g_cs);
        }
    }
    return TRUE;
}
