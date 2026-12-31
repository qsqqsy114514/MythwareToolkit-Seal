// payload.cpp — DLL 注入适配层实现
// 移植自用户改版 toolkit_main.cpp（InjectDllNow/UnloadDllNow/EnsureDllFile/
// ToggleDllFeature/RefreshDllStates），去除对老版全局 UI 变量的强耦合，
// 改为通过 payload.h 的 API 与 UI 层交互。
//
// 保留的已验证机制：
//   - RCDATA 资源释放到 %LOCALAPPDATA%\MythwareToolkit\payload（按大小复用已存在文件）
//   - GetRemoteProcAddress：本地 kernel32 偏移 + 目标进程 kernel32 基址（ASLR 正确）
//   - CreateRemoteThreadCompat：CreateRemoteThread 失败回退 NtCreateThreadEx
//   - 位数校验：32 位注入器拒绝注入 64 位进程
//   - 模块表为准的注入/卸载结果判定，卸载最多重试 3 次
#include "globals.h"
#include "payload.h"

// ─────────────────────────────────────────────────────────────
// 海豹魔改版：7 个 DLL 全部为本工程新写源码编译（32 位），全部默认开启。
// AntiMonitor 已重命名为 InputGuard（禁止输入注入，剥离取屏拦截）。
static const PAYLOAD_ITEM g_items[PAYLOAD_COUNT] = {
    {PAYLOAD_RES_BASE + 0, "创建进程报警",   "ProcAlert.dll",       "ProcAlert.dll",       TRUE},  // 修复版+熔断，默认开
    {PAYLOAD_RES_BASE + 1, "禁止创建进程",   "BlockCreateProc.dll", "BlockCreateProc.dll", FALSE}, // 默认关（按需开启）
    {PAYLOAD_RES_BASE + 2, "解除输入锁定",   "UnlockInput.dll",     "UnlockInput.dll",     TRUE},  // V2+钩子战，默认开
    {PAYLOAD_RES_BASE + 3, "禁止输入注入",   "InputGuard.dll",      "InputGuard.dll",      TRUE},  // 原AntiMonitor，默认开
    {PAYLOAD_RES_BASE + 4, "禁止结束进程",   "BlockKill.dll",       "BlockKill.dll",       TRUE},  // 默认开
    {PAYLOAD_RES_BASE + 5, "广播窗口控制",   "BroadcastCtrl.dll",   "BroadcastCtrl.dll",   TRUE},  // 默认开
    {PAYLOAD_RES_BASE + 6, "隐藏窗口(反截屏)", "HideCapture.dll",    "HideCapture.dll",     TRUE},  // 默认开
};

static DWORD  g_dwLastRetry  = 0;
static BOOL   g_enabled[PAYLOAD_COUNT] = {TRUE, FALSE, TRUE, TRUE, TRUE, TRUE, TRUE};

const PAYLOAD_ITEM* PayloadItems(void) { return g_items; }
BOOL PayloadGetEnabled(int i) { return (i >= 0 && i < PAYLOAD_COUNT) ? g_enabled[i] : FALSE; }
void PayloadSetEnabled(int i, BOOL on) { if (i >= 0 && i < PAYLOAD_COUNT) g_enabled[i] = on; }

// ── 资源释放 ────────────────────────────────────────────────
static bool ExtractResourceToFile(int resId, LPCSTR szPath) {
    HRSRC hRes = FindResource(NULL, MAKEINTRESOURCE(resId), RT_RCDATA);
    if (!hRes) return false;
    DWORD dwSize = SizeofResource(NULL, hRes);
    HGLOBAL hData = LoadResource(NULL, hRes);
    if (!hData) return false;
    LPVOID pData = LockResource(hData);
    if (!pData) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExA(szPath, GetFileExInfoStandard, &fad) &&
        fad.nFileSizeHigh == 0 && fad.nFileSizeLow == dwSize)
        return true;  // 已存在且大小一致，复用
    HANDLE hFile = CreateFileA(szPath, GENERIC_WRITE, FILE_SHARE_READ, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD dwWritten = 0;
    BOOL ok = WriteFile(hFile, pData, dwSize, &dwWritten, NULL);
    CloseHandle(hFile);
    return ok && dwWritten == dwSize;
}

static bool EnsureDllFile(const PAYLOAD_ITEM& item, char* szOut, size_t cchOut) {
    char szDir[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableA("LOCALAPPDATA", szDir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        if (!GetTempPathA(MAX_PATH, szDir)) return false;
    }
    size_t len = strlen(szDir);
    if (len > 0 && szDir[len - 1] == '\\') szDir[len - 1] = 0;
    strcat(szDir, "\\MythwareToolkit");
    CreateDirectoryA(szDir, NULL);
    strcat(szDir, "\\payload");
    CreateDirectoryA(szDir, NULL);
    _snprintf(szOut, cchOut, "%s\\%s", szDir, item.file);
    szOut[cchOut - 1] = 0;
    return ExtractResourceToFile(item.resId, szOut);
}

// ── 模块枚举 ────────────────────────────────────────────────
static DWORD_PTR GetRemoteModuleBase(DWORD dwPID, LPCSTR szModule) {
    HANDLE hSnap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, dwPID);
    if (hSnap == INVALID_HANDLE_VALUE) return 0;
    MODULEENTRY32 me = {sizeof(me)};
    DWORD_PTR base = 0;
    if (Module32First(hSnap, &me)) {
        do {
            if (_stricmp(me.szModule, szModule) == 0) { base = (DWORD_PTR)me.modBaseAddr; break; }
        } while (Module32Next(hSnap, &me));
    }
    CloseHandle(hSnap);
    return base;
}

BOOL PayloadIsLoaded(DWORD dwPID, LPCSTR szModule) {
    return GetRemoteModuleBase(dwPID, szModule) != 0;
}

static LPVOID GetRemoteProcAddress(DWORD dwPID, LPCSTR szFunc) {
    HMODULE hLocal = GetModuleHandleA("kernel32.dll");
    if (!hLocal) return NULL;
    FARPROC pLocal = GetProcAddress(hLocal, szFunc);
    if (!pLocal) return NULL;
    DWORD_PTR dwRemoteBase = GetRemoteModuleBase(dwPID, "kernel32.dll");
    if (!dwRemoteBase) return NULL;
    DWORD_PTR dwOffset = (DWORD_PTR)pLocal - (DWORD_PTR)hLocal;
    return (LPVOID)(dwRemoteBase + dwOffset);
}

typedef NTSTATUS (NTAPI *PFN_NtCreateThreadEx)(PHANDLE, ACCESS_MASK, LPVOID, HANDLE,
                                               LPVOID, LPVOID, ULONG, SIZE_T, SIZE_T, SIZE_T, LPVOID);
static HANDLE CreateRemoteThreadCompat(HANDLE hProcess, LPVOID lpStart, LPVOID lpParam) {
    HANDLE hThread = CreateRemoteThread(hProcess, NULL, 0,
        (LPTHREAD_START_ROUTINE)lpStart, lpParam, 0, NULL);
    if (hThread) return hThread;
    HMODULE hNtdll = GetModuleHandleA("ntdll.dll");
    if (!hNtdll) return NULL;
    PFN_NtCreateThreadEx p = (PFN_NtCreateThreadEx)GetProcAddress(hNtdll, "NtCreateThreadEx");
    if (!p) return NULL;
    HANDLE h = NULL;
    if (p(&h, THREAD_ALL_ACCESS, NULL, hProcess, lpStart, lpParam, 0, 0, 0, 0, NULL) >= 0)
        return h;
    return NULL;
}

// ── 注入 / 卸载 ─────────────────────────────────────────────
static bool InjectDllNow(LPCSTR szDllPath, DWORD dwPID) {
    const char* pName = strrchr(szDllPath, '\\');
    pName = pName ? pName + 1 : szDllPath;
    if (PayloadIsLoaded(dwPID, pName)) return true;
    EnableDebugPrivilege();
    HANDLE hProcess = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                  PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                  FALSE, dwPID);
    if (!hProcess) { LOG_WARN("InjectDllNow: OpenProcess %lu fail err=%lu", dwPID, GetLastError()); return false; }
    SYSTEM_INFO si; GetNativeSystemInfo(&si);
    if (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) {
        BOOL wow = FALSE;
        if (IsWow64Process(hProcess, &wow) && !wow) {
            LOG_WARN("InjectDllNow: 32-bit injector cannot inject 64-bit pid=%lu", dwPID);
            CloseHandle(hProcess); return false;
        }
    }
    SIZE_T cb = strlen(szDllPath) + 1;
    LPVOID pRemote = VirtualAllocEx(hProcess, NULL, cb, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!pRemote) { CloseHandle(hProcess); return false; }
    bool ok = false;
    if (WriteProcessMemory(hProcess, pRemote, szDllPath, cb, NULL)) {
        LPVOID pLoad = GetRemoteProcAddress(dwPID, "LoadLibraryA");
        if (pLoad) {
            HANDLE hThread = CreateRemoteThreadCompat(hProcess, pLoad, pRemote);
            if (hThread) {
                if (WaitForSingleObject(hThread, 10000) == WAIT_OBJECT_0) {
                    DWORD code = 0; GetExitCodeThread(hThread, &code); ok = (code != 0);
                }
                CloseHandle(hThread);
            }
        }
    }
    if (!ok) ok = PayloadIsLoaded(dwPID, pName);  // 以模块表为准
    VirtualFreeEx(hProcess, pRemote, 0, MEM_RELEASE);
    CloseHandle(hProcess);
    LOG_INFO("InjectDllNow: %s pid=%lu -> %s", pName, dwPID, ok ? "OK" : "FAIL");
    return ok;
}

// 卸载 BroadcastCtrl.dll 前先发注册消息 BroadcastCtrl.Unload，让 DLL 在自己的 UI 线程里
// 完成清理（停线程/摘钩子/还原窗口与子类化，返回 0x1234）。Esc 被低层键盘钩子吞掉后
// user32 会 pin 住钩子模块，仅靠 FreeLibrary 可能不会执行 DllMain(PROCESS_DETACH)。
struct PLOAD_UNLOAD_CTX { DWORD pid; UINT msg; int handled; };
static BOOL CALLBACK PayloadUnloadEnumProc(HWND h, LPARAM lp) {
    PLOAD_UNLOAD_CTX* c = (PLOAD_UNLOAD_CTX*)lp;
    DWORD wpid = 0;
    GetWindowThreadProcessId(h, &wpid);
    if (wpid != c->pid) return TRUE;
    DWORD_PTR res = 0;
    if (SendMessageTimeoutW(h, c->msg, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, &res) && res == 0x1234)
        ++c->handled;
    return TRUE;
}
static int PayloadRequestBroadcastUnload(DWORD pid) {
    UINT msg = RegisterWindowMessageW(L"BroadcastCtrl.Unload");
    if (!msg) return 0;
    PLOAD_UNLOAD_CTX ctx = { pid, msg, 0 };
    EnumWindows(PayloadUnloadEnumProc, (LPARAM)&ctx);
    return ctx.handled;
}

static bool UnloadDllNow(DWORD dwPID, LPCSTR szModule) {
    if (!PayloadIsLoaded(dwPID, szModule)) return true;
    EnableDebugPrivilege();
    if (_stricmp(szModule, "BroadcastCtrl.dll") == 0) {
        int cleaned = PayloadRequestBroadcastUnload(dwPID);
        if (cleaned > 0) LOG_INFO("UnloadDllNow: BroadcastCtrl.Unload handled x%d pid=%lu", cleaned, dwPID);
    }
    HANDLE hProcess = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                                  PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                                  FALSE, dwPID);
    if (!hProcess) return false;
    LPVOID pFree = GetRemoteProcAddress(dwPID, "FreeLibrary");
    bool ok = false;
    for (int i = 0; i < 3 && pFree; i++) {
        DWORD_PTR base = GetRemoteModuleBase(dwPID, szModule);
        if (!base) { ok = true; break; }
        HANDLE hThread = CreateRemoteThreadCompat(hProcess, pFree, (LPVOID)base);
        if (!hThread) break;
        WaitForSingleObject(hThread, 10000);
        CloseHandle(hThread);
        Sleep(300);
        if (!PayloadIsLoaded(dwPID, szModule)) { ok = true; break; }
    }
    if (!ok) ok = !PayloadIsLoaded(dwPID, szModule);
    CloseHandle(hProcess);
    LOG_INFO("UnloadDllNow: %s pid=%lu -> %s", szModule, dwPID, ok ? "OK" : "FAIL");
    return ok;
}

// ── UI 联动接口 ─────────────────────────────────────────────
// 开关状态 = 用户意图，永远先落地并返回 TRUE（复选框与状态保持一致）：
//   - 极域未运行：只记录意图，启动后由定时刷新按 g_enabled 自动补注入/不注入；
//   - 极域在运行：立即执行注入/卸载，失败也不回滚开关（开启失败由定时刷新
//     自动重试；关闭失败时 DLL 仍驻留但意图已记录，可在状态栏看到提示）。
// 旧版在极域未运行或操作失败时回滚开关，导致复选框"点不动"，已修复。
BOOL PayloadToggle(int index, HWND hOwner) {
    if (index < 0 || index >= PAYLOAD_COUNT) return FALSE;
    const PAYLOAD_ITEM& item = g_items[index];
    g_enabled[index] = !g_enabled[index];
    (void)hOwner;

    DWORD dwPID = GetProcessIDFromName(MythwareFilename ? MythwareFilename : "StudentMain.exe");
    if (!dwPID) {
        SetStatusText(UA("极域未运行：开关已记录，极域启动后自动生效"));
        LOG_INFO("PayloadToggle: %s -> %s (mythware not running, intent saved)",
                 item.name, g_enabled[index] ? "on" : "off");
        return TRUE;
    }

    bool ok;
    if (g_enabled[index]) {
        char path[MAX_PATH] = {};
        ok = EnsureDllFile(item, path, MAX_PATH) && InjectDllNow(path, dwPID);
    } else {
        ok = UnloadDllNow(dwPID, item.module);
    }
    if (!ok) {
        char buf[128];
        if (g_enabled[index])
            _snprintf(buf, sizeof(buf) - 1, UA("%s：注入失败，开关已记录，稍后自动重试"), item.name);
        else
            _snprintf(buf, sizeof(buf) - 1, UA("%s：卸载失败，可再次点击重试"), item.name);
        buf[sizeof(buf) - 1] = 0;
        SetStatusText(buf);
        LOG_WARN("PayloadToggle: %s %s failed, intent kept (%s)",
                 item.name, g_enabled[index] ? "inject" : "unload",
                 g_enabled[index] ? "on" : "off");
    }
    return TRUE;
}

void PayloadRefresh(DWORD dwPID) {
    if (!dwPID) return;
    DWORD now = GetTickCount();
    if (now - g_dwLastRetry < 10000) return;
    bool any = false;
    for (int i = 0; i < PAYLOAD_COUNT; i++)
        if (g_enabled[i] && !PayloadIsLoaded(dwPID, g_items[i].module)) { any = true; break; }
    if (!any) return;
    g_dwLastRetry = now;
    for (int i = 0; i < PAYLOAD_COUNT; i++) {
        if (!g_enabled[i] || PayloadIsLoaded(dwPID, g_items[i].module)) continue;
        char path[MAX_PATH] = {};
        if (EnsureDllFile(g_items[i], path, MAX_PATH))
            InjectDllNow(path, dwPID);
    }
}

void PayloadEmergencyReset(void) {
    DWORD dwPID = GetProcessIDFromName(MythwareFilename ? MythwareFilename : "StudentMain.exe");
    if (dwPID) {
        for (int i = 0; i < PAYLOAD_COUNT; i++)
            if (PayloadIsLoaded(dwPID, g_items[i].module))
                UnloadDllNow(dwPID, g_items[i].module);
    }
    for (int i = 0; i < PAYLOAD_COUNT; i++) g_enabled[i] = g_items[i].defaultOn;
    LOG_INFO("PayloadEmergencyReset done");
}

// ── 正常退出清理 ────────────────────────────────────────────
// 遍历全部极域进程（可能有多个 StudentMain.exe），把仍驻留的注入 DLL 全部卸载。
void PayloadCleanupOnExit(void) {
    const char* exeName = MythwareFilename ? MythwareFilename : "StudentMain.exe";
    DWORD pids[32];
    int n = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32 pe = {sizeof(pe)};
        if (Process32First(snap, &pe)) {
            do {
                if (n < 32 && _stricmp(pe.szExeFile, exeName) == 0)
                    pids[n++] = pe.th32ProcessID;
            } while (Process32Next(snap, &pe));
        }
        CloseHandle(snap);
    }
    if (n == 0) { LOG_INFO("CleanupOnExit: no Mythware process, nothing to do"); return; }
    LOG_INFO("CleanupOnExit: %d Mythware process(es), unloading injected DLLs...", n);
    int unloaded = 0;
    for (int k = 0; k < n; k++) {
        for (int i = 0; i < PAYLOAD_COUNT; i++) {
            if (PayloadIsLoaded(pids[k], g_items[i].module) &&
                UnloadDllNow(pids[k], g_items[i].module))
                ++unloaded;
        }
    }
    LOG_INFO("CleanupOnExit: done, unloaded=%d", unloaded);
}
