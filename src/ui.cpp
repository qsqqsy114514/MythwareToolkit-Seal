// ui.cpp — 主窗口控件创建
// 布局完全对齐 v1.3-新版（D:\极域系列\极域逆向\01_工具与套件\极域工具包V1.2.2(Modified Edition)\v1.3-新版）：
//   528x330 主窗口 + SysLink/关于 + 密码框 + 两个大按钮 + 右侧解除禁用工具分组 +
//   y=176 功能开关行 + y=192 DLL注入功能分组框（2 行 4 列网格）+ 状态栏。
// 海豹魔改版独有的 退出黑屏/显隐悬浮窗 放在 DLL 网格第 2 行第 3 列（v1.3 黑屏窗口控制的空位）。
#include "ui.h"
#include "payload_ui.h"

void CreateAllControls(HWND hwnd, HINSTANCE hi) {
    // ── 顶部（v1.3 原坐标）──
    TxLnk = CreateWindow("SysLink",
        UA("海豹魔改版 <a href=\"https://github.com/BengbuGuards/MythwareToolkit\">GitHub</a>"),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP, 8, 8, 120, 20, hwnd, HMENU(1001), hi, NULL);
    BtAbt = CreateWindow(WC_BUTTON, UA("关于/帮助"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        166, 3, 90, 30, hwnd, HMENU(1002), hi, NULL);

    char str[BUFSIZ] = {}; std::string psd;
    if (!GetMythwarePasswordFromRegedit(str)) psd = AS("获取密码失败"); else psd = str;
    CreateWindowEx(WS_EX_CLIENTEDGE, WC_EDIT, psd.c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_READONLY,
        8, 36, 248, 20, hwnd, HMENU(1003), hi, NULL);

    CreateWindow(WC_BUTTON, UA("杀掉学生机房管理助手"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        8, 64, 248, 50, hwnd, HMENU(1013), hi, NULL);
    BtKmw = CreateWindow(WC_BUTTON, UA("杀掉极域"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_SPLITBUTTON,
        8, 122, 248, 50, hwnd, HMENU(1004), hi, NULL);

    // ── 右侧：解除禁用工具（v1.3 原坐标）──
    CreateWindow(WC_BUTTON, UA("解除禁用工具"), WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 264, 8, 248, 98, hwnd, NULL, hi, NULL);
    CreateWindow(WC_BUTTON, UA("一键解禁系统程序"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        272, 28, 112, 30, hwnd, HMENU(1007), hi, NULL);
    CreateWindow(WC_BUTTON, UA("重启资源管理器"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        392, 28, 112, 30, hwnd, HMENU(1010), hi, NULL);
    CreateWindow(WC_BUTTON, UA("解除极域网络限制"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        272, 66, 112, 30, hwnd, HMENU(1008), hi, NULL);
    CreateWindow(WC_BUTTON, UA("解除极域U盘限制"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        392, 66, 112, 30, hwnd, HMENU(1009), hi, NULL);

    // ── 第二排：广播窗口化 / 动态密码计算器 / 内嵌工具 ──
    CreateWindow(WC_BUTTON, UA("广播窗口化"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED,
        264, 112, 120, 30, hwnd, HMENU(1014), hi, NULL);
    CreateWindow(WC_BUTTON, UA("动态密码计算器(&P)"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        392, 112, 120, 30, hwnd, HMENU(1015), hi, NULL);
    CreateWindow(WC_BUTTON, "MeltdownDFC", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        264, 150, 120, 22, hwnd, HMENU(1019), hi, NULL);
    CreateWindow(WC_BUTTON, "crdisk", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        392, 150, 120, 22, hwnd, HMENU(1020), hi, NULL);

    // ── 功能开关行（v1.3 原坐标 y=176，压缩后容纳“悬浮窗”）──
    BtTop = CreateWindow(WC_BUTTON, UA("置顶此窗口"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        8, 176, 77, 18, hwnd, HMENU(1016), hi, NULL);
    SendMessage(BtTop, BM_SETCHECK, BST_CHECKED, 0);
    BtCur = CreateWindow(WC_BUTTON, UA("解除鼠标限制"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        89, 176, 100, 18, hwnd, HMENU(1017), hi, NULL);
    BtKbh = CreateWindow(WC_BUTTON, UA("解键盘锁"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        193, 176, 76, 18, hwnd, HMENU(1018), hi, NULL);
    BtSnp = CreateWindow(WC_BUTTON, UA("防止截屏"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        273, 176, 66, 18, hwnd, HMENU(1011), hi, NULL);
    SendMessage(BtSnp, BM_SETCHECK, BST_CHECKED, 0); SendMessage(hwnd, WM_COMMAND, 1011, 0);
    BtWnd = CreateWindow(WC_BUTTON, UA("鼠标监测弹窗"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        343, 176, 100, 18, hwnd, HMENU(1012), hi, NULL);
    HWND hFloat = CreateWindow(WC_BUTTON, UA("悬浮窗"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        447, 176, 65, 18, hwnd, HMENU(1022), hi, NULL);
    SendMessage(hFloat, BM_SETCHECK, BST_CHECKED, 0);   // 悬浮窗启动时已创建

    // ── DLL注入功能分组框（v1.3 原坐标 8,192 504x80，7 个 DLL 开关）──
    CreateInjectionPanel(hwnd, hi);
    // 海豹魔改版独有：占用 v1.3 网格第 2 行第 4 列空位（payload 只占 7 格，此格空闲）
    HWND hBlack = CreateWindow(WC_BUTTON, UA("黑屏窗口控制"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        388, 236, 120, 20, hwnd, HMENU(1021), hi, NULL);
    SendMessage(hBlack, BM_SETCHECK, BST_CHECKED, 0);   // 默认开启（WM_CREATE 里发 1021 生效）

    // ── 状态栏 ──
    TxOut = CreateWindow(STATUSCLASSNAME, UA("等待操作"), WS_CHILD | WS_VISIBLE,
        0, 0, 0, 0, hwnd, HMENU(1005), hi, NULL);
    int pts[2] = {352, -1}; SendMessage(TxOut, SB_SETPARTS, WPARAM(2), LPARAM(pts));
}
