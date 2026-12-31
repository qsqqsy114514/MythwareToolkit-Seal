// payload_ui.h — 注入模块面板
#pragma once
#include <windows.h>

// 在 hwnd 上按 v1.3-新版样式创建"DLL注入功能"分组框 + 7 个复选框（ctrlId 2000..2006）
// 网格：2 行 4 列，位置与 v1.3 完全一致（第 2 行第 3 列留给主窗口放海豹魔改版独有按钮）
void CreateInjectionPanel(HWND hwnd, HINSTANCE hi);

// 在 WM_COMMAND 中转发：若 wParam 落在 2000..2006 则处理并 TRUE
BOOL HandleInjectionCommand(WORD ctrlId, HWND hwnd);

// 定时刷新（极域重启后自动补注入）
void InjectionTimerTick(DWORD dwMythwarePID);

// 启动联动：若"解除输入锁定"处于开启状态，自动勾上并触发 解键盘锁(1018)/解除鼠标限制(1017)
void InjectionStartupLinkage(HWND hwnd);
