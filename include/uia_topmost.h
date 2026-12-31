// uia_topmost.h — UIAccess 令牌 Z 序置顶（免清单 / 免签名）
//
// 原版靠清单 uiAccess="true" + 自签名 + Program Files 让系统给进程 TokenUIAccess，
// 但多数机器上会报“从服务器返回了一个参照”（A referral was returned from the server）。
// 现在改成运行时拿 UIAccess：管理员 → SYSTEM 辅助阶段 → 给原管理员令牌副本开
// TokenUIAccess → 重启自身。取得 UIAccess 后进程窗口进入 ZBID_UIACCESS 分层。
#pragma once

#include <windows.h>
#include <string>
#include <vector>

// 真实系统版本（RtlGetVersion；不受清单 supportedOS / 兼容性垫片影响）
struct RealOsVersion {
    DWORD major;
    DWORD minor;
    DWORD build;
};
RealOsVersion GetRealOsVersion();

// Windows 8 (6.2)+ 才引入窗口 Z 序分层（ZBID_DESKTOP … ZBID_SYSTEM_TOOLS / ZBID_UIACCESS）。
// Win7 及以下没有分层：普通 SetWindowPos(HWND_TOPMOST) 本身就是最顶层，不需要 UIAccess。
bool IsZOrderBandSupported();

// 当前进程令牌是否带 TokenUIAccess
bool IsCurrentProcessUIAccess();

// 当前置顶档位说明（给主界面“系统版本”文本用）
std::string GetUiaTopmostStatusText();

// 启动入口：必须在创建任何窗口之前调用。
// 返回值 >= 0：当前进程应立即以该退出码结束（已交棒给带 UIAccess 的接管进程，
//              或当前是 SYSTEM 辅助阶段且已完成任务）。
// 返回值 -1：继续正常流程（已是 UIAccess、系统版本无 Z 序分层、或回退为普通置顶）。
int UiaTopmostStartup(const std::vector<std::wstring>& rawArgs);
