// hooks.cpp — 键盘/鼠标钩子线程、窗口置顶线程
#include "globals.h"

LRESULT CALLBACK HookProc(int nCode, WPARAM wParam, LPARAM lParam) {
    return CallNextHookEx(NULL, nCode, wParam, lParam);
}

// 低级钩子必须由带消息循环的线程持有：回调通过该线程的消息队列派发。
// 旧实现每 25ms 反复 Set/Unhook 且线程不泵消息，钩子链里挂着一个不响应的 WH_KEYBOARD_LL，
// 会拖死系统输入派发并让其它低级键盘钩子（如黑屏 Esc 切换）收不到按键。
DWORD WINAPI KeyHookThreadProc(LPVOID lpParameter) {
    HMODULE hModule = GetModuleHandle(NULL);
    kbdHook = (HHOOK)SetWindowsHookExW(WH_KEYBOARD_LL, (HOOKPROC)HookProc, hModule, 0);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

DWORD WINAPI MouseHookThreadProc(LPVOID lpParameter) {
    HMODULE hModule = GetModuleHandle(NULL);
    mseHook = (HHOOK)SetWindowsHookExW(WH_MOUSE_LL, (HOOKPROC)HookProc, hModule, 0);
    ClipCursor(NULL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

// 轮询维持置顶：100ms 间隔（用户指定）。
// Win8+ 启动时已通过令牌取得 UIAccess，窗口位于最高分层 ZBID_UIACCESS，
// 这里再调 HWND_TOPMOST 就排在 UIACCESS 层最上面；Win7 及以下无分层，普通置顶即最顶层。
// 高频轮询保留为兜底（与其它置顶窗口反复抢 Z 序时始终压回去）。
DWORD WINAPI ThreadProc(LPVOID lpParameter) {
    while (true) {
        if (hwnd && IsWindow(hwnd) && IsWindowVisible(hwnd)) {
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            Sleep(100);
        } else {
            Sleep(1000);
        }
    }
    return 0L;
}
