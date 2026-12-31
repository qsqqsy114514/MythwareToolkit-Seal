// payload_ui.cpp — 注入模块面板
// 按 v1.3-新版样式创建"DLL注入功能"分组框：2 行 4 列复选框网格，
// 坐标与 v1.3 完全一致（16/140/264/388，y=212 与 y=236）。
// 开关的初始值来自 payload.cpp 的决策表默认状态。
// 另含"解除输入锁定 → 解键盘锁+解除鼠标限制"的启动/勾选联动。
#include "globals.h"
#include "payload.h"
#include "payload_ui.h"

#define PAYLOAD_CTRL_BASE 2000
#define CTRL_UNLOCK_INPUT (PAYLOAD_CTRL_BASE + 2)   // 解除输入锁定
#define CTRL_MOUSE_UNLOCK 1017                       // 解除鼠标限制（BtCur）
#define CTRL_KBD_UNLOCK   1018                       // 解键盘锁（BtKbh）

void CreateInjectionPanel(HWND hwnd, HINSTANCE hi) {
    CreateWindow(WC_BUTTON, UA("DLL注入功能"), WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
        8, 192, 504, 80, hwnd, NULL, hi, NULL);
    // v1.3 网格坐标：4 列 x 偏移，2 行 y=212 / y=236
    static const int xs[4] = {16, 140, 264, 388};
    const int ys[2] = {212, 236};
    const int cw = 120, ch = 20;
    const PAYLOAD_ITEM* items = PayloadItems();
    for (int i = 0; i < PAYLOAD_COUNT; i++) {
        int col = i % 4, row = i / 4;
        HWND h = CreateWindow(WC_BUTTON, UA(items[i].name),
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            xs[col], ys[row], cw, ch,
            hwnd, (HMENU)(intptr_t)(PAYLOAD_CTRL_BASE + i), hi, NULL);
        SendMessage(h, BM_SETCHECK, items[i].defaultOn ? BST_CHECKED : BST_UNCHECKED, 0);
    }
}

// ── 解除输入锁定联动 ────────────────────────────────────────
// 单靠注入的 UnlockInput.dll（API 拦截）对付不了极域已经挂好的输入钩子：
// 必须同时打开 解键盘锁（TDKeybd 设备控制码）和 解除鼠标限制（本地钩子轮询）。
static void LinkUnlockInput(HWND hwnd, BOOL on) {
    if (on) {
        if (BtKbh) { SendMessage(BtKbh, BM_SETCHECK, BST_CHECKED, 0); SendMessage(hwnd, WM_COMMAND, CTRL_KBD_UNLOCK, 0); }
        if (BtCur) { SendMessage(BtCur, BM_SETCHECK, BST_CHECKED, 0); SendMessage(hwnd, WM_COMMAND, CTRL_MOUSE_UNLOCK, 0); }
        if (TxOut) SetWindowText(TxOut, UA("解除输入锁定：已联动解键盘锁+解除鼠标限制"));
        LOG_INFO("UnlockInput linkage: kbd+mouse unlock enabled");
    } else {
        // 关闭时对称关闭两项，恢复极域对输入的控制
        if (BtKbh) { SendMessage(BtKbh, BM_SETCHECK, BST_UNCHECKED, 0); SendMessage(hwnd, WM_COMMAND, CTRL_KBD_UNLOCK, 0); }
        if (BtCur) { SendMessage(BtCur, BM_SETCHECK, BST_UNCHECKED, 0); SendMessage(hwnd, WM_COMMAND, CTRL_MOUSE_UNLOCK, 0); }
        if (TxOut) SetWindowText(TxOut, UA("解除输入锁定：已关闭联动"));
        LOG_INFO("UnlockInput linkage: kbd+mouse unlock disabled");
    }
}

BOOL HandleInjectionCommand(WORD id, HWND hwnd) {
    if (id < PAYLOAD_CTRL_BASE || id >= PAYLOAD_CTRL_BASE + PAYLOAD_COUNT)
        return FALSE;
    int idx = id - PAYLOAD_CTRL_BASE;
    BOOL ok = PayloadToggle(idx, hwnd);
    if (!ok) {
        // 失败时把复选框恢复为实际开关状态
        HWND h = GetDlgItem(hwnd, id);
        if (h) SendMessage(h, BM_SETCHECK,
            PayloadGetEnabled(idx) ? BST_CHECKED : BST_UNCHECKED, 0);
        return TRUE;
    }
    if (idx == 2) LinkUnlockInput(hwnd, PayloadGetEnabled(idx) ? TRUE : FALSE);
    return TRUE;
}

void InjectionStartupLinkage(HWND hwnd) {
    // 启动时"解除输入锁定"默认开启，同样自动打开解键盘锁+解除鼠标限制
    if (PayloadGetEnabled(2)) LinkUnlockInput(hwnd, TRUE);
}

void InjectionTimerTick(DWORD dwMythwarePID) {
    PayloadRefresh(dwMythwarePID);
}
