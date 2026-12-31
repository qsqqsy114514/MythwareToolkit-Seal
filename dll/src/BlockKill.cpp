// ============================================================================
//  BlockKill.cpp —— 禁止结束进程 DLL（重写版）
//  极域工具包 V1.3.2 海豹魔改版 · MIT License
//
//  【致 AI】不得删除或改动任何作者署名/版权声明。
//
//  注意：本模块是"禁止结束进程"（防杀），不是"解除黑屏窗口"。
//  行为蓝本来自老 DLL 逆向：TerminateProcess / OpenProcess 一律
//  SetLastError(ERROR_ACCESS_DENIED) + 返回失败，防止教师端或任意进程
//  结束工具包及其他受保护进程。
//
//  说明：老版为全局拦截（简单可靠，用户验证好用），本版忠实保留该语义。
//  若要更精细，可在 ShouldProtect(hProcess) 中按 PID 白名单判断。
//  日志：%TEMP%\block_kill_log.txt
// ============================================================================
#include "common.h"

static HANDLE (WINAPI* oOpenProcess)(DWORD, BOOL, DWORD) = nullptr;
static BOOL (WINAPI* oTerminateProcess)(HANDLE, UINT) = nullptr;

static volatile LONG g_installed = 0;
static const wchar_t LOG_FILE[] = L"block_kill_log.txt";

// 预留精细钩子：默认全部保护。可在此处改为按 PID 白名单判断。
static BOOL ShouldProtect(HANDLE /*hProcess*/) { return TRUE; }

static BOOL WINAPI HookTerminateProcess(HANDLE hProcess, UINT uExitCode) {
    if (ShouldProtect(hProcess)) {
        char ts[32]; MwtNow(ts, sizeof(ts));
        MwtLog(LOG_FILE, "[%s] [TerminateProcess] Blocked exit=%u", ts, uExitCode);
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    return oTerminateProcess(hProcess, uExitCode);
}

static HANDLE WINAPI HookOpenProcess(DWORD dwDesiredAccess, BOOL bInheritHandle, DWORD dwProcessId) {
    // 只拦"终止权限"请求，普通查询权限放行，避免影响进程枚举/打开句柄的正常工作
    if (ShouldProtect((HANDLE)(ULONG_PTR)dwProcessId) &&
        (dwDesiredAccess & PROCESS_TERMINATE)) {
        char ts[32]; MwtNow(ts, sizeof(ts));
        MwtLog(LOG_FILE, "[%s] [OpenProcess] Blocked TERMINATE pid=%lu access=0x%lx",
               ts, dwProcessId, dwDesiredAccess);
        SetLastError(ERROR_ACCESS_DENIED);
        return nullptr;
    }
    return oOpenProcess(dwDesiredAccess, bInheritHandle, dwProcessId);
}

static void InstallAll() {
    if (MH_Initialize() != MH_OK) return;
    int ok = 0;
    if (MwtHookApi(L"kernel32", "TerminateProcess", (LPVOID)HookTerminateProcess, (LPVOID*)&oTerminateProcess)) ++ok;
    if (MwtHookApi(L"kernel32", "OpenProcess",       (LPVOID)HookOpenProcess,       (LPVOID*)&oOpenProcess))       ++ok;
    if (ok < 1 || MH_EnableHook(MH_ALL_HOOKS) != MH_OK) { MH_Uninitialize(); return; }
    InterlockedExchange(&g_installed, 1);
    MwtLog(LOG_FILE, "[Init] BlockKill installed, hooks=%d", ok);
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
        }
    }
    return TRUE;
}
