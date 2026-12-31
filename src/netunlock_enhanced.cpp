// netunlock_enhanced.cpp — 增强版网络解禁
// 移植自 IceFloe/CIM2 client.cpp（作者 Cheat_seal，MIT License，署名原样保留），
// 用于替换上游 v1.3.2 bypass.cpp 中较弱的 RemoveNetworkRestrictions。
//
// 极域的网络限制是两条互相独立的链路（见 00_总览\网络限制原理与解除.md）：
//   A. 整网阻断：内核驱动 TDNetFilter，设备 \\.\TDNetFilter，IOCTL 0x120014 = 关闭过滤
//   B. HTTP 拦截：Winsock LSP（LibWebFilterSpi32/64），要摘 Winsock 目录条目
// 两条都要处理，少一条就是“点了没反应/只解除一半”。
//
// 本文件步骤：
//   1. SendNetFilterStopCmd — IOCTL 0x120014 关闭驱动过滤（v1.3 的核心步骤）
//   2. KillPolicyHolders    — 杀掉持续下发策略的 MasterHelper/GATESRV
//   3. StopService          — 停掉 TDNetFilter，策略不会马上被重新下发
//   4. RemoveJyLsp          — 摘除极域 LibWebFilterSpi 的 Winsock LSP（WOW64 双视图）
//   5. RestoreHosts         — 去掉极域 127.0.0.1 重定向（原子替换，保留 localhost）
//
// 说明：client.cpp 中的署名声明按原样保留，本文件不删除/改动任何作者署名。

#include <winsock2.h>
#include <ws2spi.h>
#include "globals.h"

// 只停服务，不改成 disabled：禁用要重启才生效，还会把极域弄成半残
static bool EnhancedStopService(LPCWSTR name) {
    SC_HANDLE scm = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    if (!scm) return false;
    SC_HANDLE svc = OpenServiceW(scm, name, SERVICE_STOP);
    if (!svc) { CloseServiceHandle(scm); return false; }
    SERVICE_STATUS ss = {};
    BOOL ok = ControlService(svc, SERVICE_CONTROL_STOP, &ss);
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok != FALSE;
}

// 驱动层：向 \\.\TDNetFilter 发 0x120014 = 关闭过滤
// 融合时只保留了“停服务”，这一段被漏掉，所以才会一直“解不掉”
static bool EnhancedSendNetFilterStopCmd() {
    HANDLE h = CreateFileA("\\\\.\\TDNetFilter", GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        LOG_WARN("TDNetFilter open failed: err=%lu", GetLastError());
        return false;
    }
    DWORD br = 0;
    BOOL ok = DeviceIoControl(h, 0x120014, NULL, 0, NULL, 0, &br, NULL);
    if (!ok) LOG_WARN("TDNetFilter IOCTL 0x120014 failed: err=%lu", GetLastError());
    CloseHandle(h);
    return ok != FALSE;
}

// 杀掉持续下发策略的守护进程（有 LibTDProcHook 自保护，杀不掉属正常）
static bool EnhancedKillPolicyHolders() {
    bool m = KillProcess(GetProcessIDFromName("MasterHelper.exe"), KILL_DEFAULT);
    bool g = KillProcess(GetProcessIDFromName("GATESRV.exe"), KILL_DEFAULT);
    LOG_INFO("  kill MasterHelper=%d GATESRV=%d", (int)m, (int)g);
    return m || g;
}

// 摘除极域 LibWebFilterSpi 的 Winsock LSP
static bool EnhancedRemoveJyLsp() {
    static const wchar_t* keys[2] = {
        L"SYSTEM\\CurrentControlSet\\Services\\WinSock2\\Parameters\\"
        L"Protocol_Catalog9\\Catalog_Entries",
        L"SYSTEM\\CurrentControlSet\\Services\\WinSock2\\Parameters\\"
        L"Protocol_Catalog9\\Catalog_Entries64"
    };
    HMODULE ws2 = LoadLibraryW(L"ws2_32.dll");
    if (!ws2) return false;
    typedef INT (WINAPI *PFN_WSCDEINSTALL)(LPGUID, LPINT);
    PFN_WSCDEINSTALL fn32 = (PFN_WSCDEINSTALL)GetProcAddress(ws2, "WSCDeinstallProvider");
    PFN_WSCDEINSTALL fn64 = (PFN_WSCDEINSTALL)GetProcAddress(ws2, "WSCDeinstallProvider64_32");
    int removed = 0;
    for (int k = 0; k < 2; ++k) {
        REGSAM sam = KEY_READ | (k ? KEY_WOW64_64KEY : KEY_WOW64_32KEY);
        HKEY root = NULL;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, keys[k], 0, sam, &root) != ERROR_SUCCESS)
            continue;
        for (DWORD idx = 0;; ++idx) {
            wchar_t sub[256]; DWORD sublen = 256;
            if (RegEnumKeyExW(root, idx, sub, &sublen, NULL, NULL, NULL, NULL) != ERROR_SUCCESS)
                break;
            HKEY sk = NULL;
            if (RegOpenKeyExW(root, sub, 0, sam, &sk) != ERROR_SUCCESS) continue;
            BYTE blob[2048]; DWORD size = sizeof(blob), type = 0;
            bool match = false;
            if (RegQueryValueExW(sk, L"PackedCatalogItem", NULL, &type, blob, &size) == ERROR_SUCCESS && size >= 36) {
                const wchar_t* needle = L"LibWebFilterSpi";
                size_t nb = wcslen(needle) * sizeof(wchar_t);
                for (DWORD i = 0; i + nb <= size; ++i)
                    if (memcmp(blob + i, needle, nb) == 0) { match = true; break; }
            }
            RegCloseKey(sk);
            if (!match) continue;
            GUID guid; memcpy(&guid, blob + 20, sizeof(guid));
            INT err = 0;
            INT rc = (k && fn64) ? fn64(&guid, &err) : ((!k && fn32) ? fn32(&guid, &err) : -1);
            if (rc == 0) ++removed;
        }
        RegCloseKey(root);
    }
    FreeLibrary(ws2);
    return removed > 0;
}

static bool HostsLineIsJyRedirect(const char* s, size_t n) {
    if (n < 9 || memcmp(s, "127.0.0.1", 9) != 0) return false;
    if (n == 9) return true;
    if (s[9] != ' ' && s[9] != '\t') return false;
    size_t i = 9;
    while (i < n && (s[i] == ' ' || s[i] == '\t')) ++i;
    return !(n - i >= 9 && _strnicmp(s + i, "localhost", 9) == 0);
}

// 恢复 hosts：整体读→过滤→临时文件→FlushFileBuffers→MoveFileEx 原子替换
static bool EnhancedRestoreHosts() {
    const wchar_t* path = L"C:\\Windows\\System32\\drivers\\etc\\hosts";
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::string hosts; char buf[4096]; DWORD rd = 0;
    while (ReadFile(f, buf, sizeof(buf), &rd, NULL) && rd > 0) hosts.append(buf, rd);
    CloseHandle(f);
    std::string filtered; bool changed = false; size_t pos = 0;
    while (pos < hosts.size()) {
        size_t nl = hosts.find('\n', pos);
        size_t next = (nl == std::string::npos) ? hosts.size() : nl + 1;
        const char* begin = hosts.data() + pos;
        size_t len = next - pos, first = 0;
        while (first < len && (begin[first] == ' ' || begin[first] == '\t')) ++first;
        if (len - first >= 9 && HostsLineIsJyRedirect(begin + first, len - first)) changed = true;
        else { filtered.append(begin, len); if (nl == std::string::npos) filtered += '\n'; }
        pos = next;
    }
    if (!changed) return false;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    wcscat_s(tmp, MAX_PATH, L"mwt_hosts.tmp");
    HANDLE o = CreateFileW(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (o == INVALID_HANDLE_VALUE) return false;
    DWORD wr = 0;
    WriteFile(o, filtered.data(), (DWORD)filtered.size(), &wr, NULL);
    FlushFileBuffers(o);
    CloseHandle(o);
    BOOL moved = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
    return moved != FALSE;
}

// ── 对外接口 ────────────────────────────────────────────────
// 增强版解除网络限制：先关驱动过滤（整网阻断），再摘 LSP / 恢复 hosts（HTTP 拦截）。
// 返回实际生效的动作数；hwnd 非空时顺带把结果写进状态框。
int RemoveNetworkRestrictionsEnhanced(HWND hwnd) {
    LOG_INFO("RemoveNetworkRestrictionsEnhanced start (elevation=%d)", (int)eLevel);
    int done = 0;
    if (EnhancedSendNetFilterStopCmd())   { ++done; LOG_INFO("  TDNetFilter filtering OFF (0x120014)"); }
    if (EnhancedKillPolicyHolders())      { ++done; LOG_INFO("  MasterHelper/GATESRV killed"); }
    if (EnhancedStopService(L"TDNetFilter")) { ++done; LOG_INFO("  TDNetFilter service stopped"); }
    if (EnhancedRemoveJyLsp())            { ++done; LOG_INFO("  LSP removed"); }
    if (EnhancedRestoreHosts())           { ++done; LOG_INFO("  hosts restored"); }
    LOG_INFO("RemoveNetworkRestrictionsEnhanced done: %d actions", done);
    if (hwnd) SetWindowText(hwnd, done ? UA("网络限制解除完成") : UA("未检测到网络限制"));
    return done;
}
