// payload.h — DLL 注入适配层（版本A：复用老版已验证 DLL 二进制）
// 从用户改版 toolkit_main.cpp 的注入模块移植并模块化。
// 版本A 的 payload 全部来自老版 exe 资源段提取的 7 个 DLL（见 /workspace/逆向提取资源/）。
#pragma once

#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

// 功能项定义：资源 ID / 界面名 / 释放文件名 / 目标进程内模块名 / 默认开关
typedef struct _PAYLOAD_ITEM {
    int     resId;        // RT_RCDATA 资源 ID（10..16）
    LPCSTR  name;         // 界面显示名
    LPCSTR  file;         // 释放到磁盘的文件名
    LPCSTR  module;       // 目标进程内模块名（判断是否已加载）
    BOOL    defaultOn;    // 默认是否开启（按新版决策表）
} PAYLOAD_ITEM;

// 版本A 的 7 个 payload（顺序与老版 dllList 一致；defaultOn 按规划决策表调整）
//   ID10 ProcAlert        → 老版无报警，版本A 仍复用老二进制但默认“关”（等海豹魔改版重写后默认开）
//   ID11 BlockCreateProc  → 默认关（与 ProcAlert 二选一）
//   ID12 UnlockInput      → 老版 v1 有问题；版本A 用 Shared v2 重编译同名替换，默认开
//   ID13 AntiMonitor      → 老版含粗暴取屏拦截；版本A 默认关（海豹魔改版改为 InputGuard 后默认开）
//   ID14 BlockKill        → 防杀进程，默认开
//   ID15 BroadcastCtrl    → 广播窗口控制，默认开
//   ID16 HideCapture      → 反截屏（只截到桌面），默认开
#define PAYLOAD_COUNT 7
#define PAYLOAD_RES_BASE 10

// 按 index 切换功能（注入/卸载）；hOwner 用于错误提示，可为 NULL
BOOL PayloadToggle(int index, HWND hOwner);

// 查询目标进程是否已加载某 payload 模块
BOOL PayloadIsLoaded(DWORD dwPID, LPCSTR szModule);

// 极域重启后自动补注入所有“已开启但未加载”的项（内部做 10 秒节流）
void PayloadRefresh(DWORD dwPID);

// 读取/设置某项的开关状态（基于配置文件持久化）
BOOL PayloadGetEnabled(int index);
void PayloadSetEnabled(int index, BOOL enabled);

// 紧急自愈：卸载全部已注入 DLL + 关闭全部 hook
void PayloadEmergencyReset(void);

// 正常退出清理：把仍驻留在所有极域进程里的注入 DLL 全部卸载
//（遍历全部 StudentMain.exe 进程 × 7 个模块，已加载才卸；BroadcastCtrl
//  先走 BroadcastCtrl.Unload 自清理再 FreeLibrary）
void PayloadCleanupOnExit(void);

// 供 UI 层读取的只读项表
const PAYLOAD_ITEM* PayloadItems(void);

#ifdef __cplusplus
}
#endif
