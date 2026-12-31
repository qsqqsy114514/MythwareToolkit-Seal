// uia_topmost.cpp — UIAccess 令牌 Z 序置顶（思路抄自 E:\海豹\权限和进程\UIAccess置顶.cpp）
//
// 原版用清单 uiAccess="true" + 自签名 + Program Files 换 UIAccess，结果很多机器弹
// “从服务器返回了一个参照”（A referral was returned from the server），装证书 / 写注册表
// 也修不好。这里改成运行时拿 UIAccess，完全不依赖清单、签名和安装目录：
//
//   阶段 0（管理员进程，用户启动或 runas 提权后）：
//       启用 SeDebug 后打开同会话 winlogon.exe（优先；Win8.1+ 的 lsass 是 PPL 打不开）
//       或 lsass.exe 的 SYSTEM 令牌，CreateProcessWithTokenW 启动自身并带上
//       --uia-sys=<阶段0的PID>。阶段 0 等辅助进程结束：退出码 0 说明最终进程已经拉起，
//       阶段 0 直接退出交棒；否则继续以普通置顶运行（不影响原有功能）。
//
//   阶段 1（SYSTEM 辅助进程，--uia-sys=<pid>）：
//       SYSTEM 令牌默认带 SeTcbPrivilege，才能 SetTokenInformation(TokenUIAccess)。
//       它打开阶段 0 的进程令牌（管理员 + 用户自己的 HKCU / 网络凭据），复制成主令牌，
//       置 TokenUIAccess=TRUE，再 CreateProcessWithTokenW 启动最终进程（--uia-final）。
//       阶段 0 令牌打不开时依次回退 explorer.exe 令牌（原样例做法）、自身 SYSTEM 令牌。
//
//   阶段 2（最终进程，--uia-final）：
//       令牌 = 原管理员令牌 + UIAccess。窗口进入最高 Z 序分层 ZBID_UIACCESS，
//       之后普通 SetWindowPos(HWND_TOPMOST) 即可压过极域全屏广播 / 黑屏 / 任务管理器。
//
// Windows 版本判断（“首先这个版本得有 Z 序才能用 Z 序”）：
//   Z 序分层（ZBID_*，含 ZBID_SYSTEM_TOOLS、ZBID_UIACCESS）从 Windows 8 (6.2) 才有。
//   Win7 (6.1) 及以下没有分层，SetWindowPos(HWND_TOPMOST) 本身就是最顶层，拿 UIAccess
//   也换不来更高 Z 序；因此版本 < 6.2 直接跳过整套令牌流程，走普通置顶。

#include "globals.h"
#include "uia_topmost.h"
#include <algorithm>
#include <cstdlib>

namespace {

const wchar_t* const kFlagElevated  = L"--uia-elevated";   // 已经由本程序 runas 提权过，别再提
const wchar_t* const kFlagFinal     = L"--uia-final";      // 最终进程：UIAccess 已就绪
const wchar_t* const kFlagSysPrefix = L"--uia-sys=";       // SYSTEM 辅助阶段 + 阶段 0 的 PID
const DWORD kHelperWaitMs    = 15000;   // 阶段 0 等待 SYSTEM 辅助进程的上限
const size_t kMaxExePath     = 4096;

// ── 参数解析 ──────────────────────────────────────────────
struct ParsedArgs {
    std::vector<std::wstring> user;   // 去掉 --uia-* 内部标记后的原始参数（-s / -net 等原样保留）
    bool  elevatedFlag = false;
    bool  finalFlag    = false;
    bool  sysHelper    = false;
    DWORD hostPid      = 0;
};

ParsedArgs ParseArgs(const std::vector<std::wstring>& raw) {
    ParsedArgs a;
    const size_t prefixLen = wcslen(kFlagSysPrefix);
    for (const std::wstring& s : raw) {
        if (s == kFlagElevated) { a.elevatedFlag = true; continue; }
        if (s == kFlagFinal)    { a.finalFlag    = true; continue; }
        if (s.compare(0, prefixLen, kFlagSysPrefix) == 0) {
            a.sysHelper = true;
            a.hostPid   = (DWORD)wcstoul(s.c_str() + prefixLen, NULL, 10);
            continue;
        }
        a.user.push_back(s);
    }
    return a;
}

// ── 权限 / 令牌 ───────────────────────────────────────────
bool EnablePrivilege(LPCWSTR name) {
    HANDLE hToken = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return false;
    bool ok = false;
    LUID luid;
    if (LookupPrivilegeValueW(NULL, name, &luid)) {
        TOKEN_PRIVILEGES tp = {};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        SetLastError(ERROR_SUCCESS);
        if (AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), NULL, NULL) &&
            GetLastError() == ERROR_SUCCESS)
            ok = true;
    }
    CloseHandle(hToken);
    return ok;
}

bool TokenHasUIAccessValue(HANDLE hToken) {
    DWORD val = 0, len = 0;
    if (!GetTokenInformation(hToken, TokenUIAccess, &val, sizeof(val), &len)) return false;
    return val != 0;
}

bool SetTokenUIAccess(HANDLE hToken) {
    BOOL f = TRUE;
    if (!SetTokenInformation(hToken, TokenUIAccess, &f, sizeof(f))) {
        LOG_WARN("SetTokenInformation(TokenUIAccess) failed err=%lu", GetLastError());
        return false;
    }
    if (!TokenHasUIAccessValue(hToken)) {
        LOG_WARN("SetTokenInformation(TokenUIAccess) ok but token still has no UIAccess");
        return false;
    }
    return true;
}

HANDLE OpenProcessForQuery(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) h = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, pid);
    return h;
}

// 复制指定进程的主令牌；wantUIAccess=true 时把副本的 TokenUIAccess 置 TRUE（需 SYSTEM / SeTcbPrivilege）
bool MakePrimaryTokenFromPid(DWORD pid, bool wantUIAccess, HANDLE* out) {
    if (out) *out = NULL;
    if (!out || !pid) return false;

    HANDLE hProc = OpenProcessForQuery(pid);
    if (!hProc) {
        LOG_WARN("OpenProcess(pid=%lu) for token failed err=%lu", pid, GetLastError());
        return false;
    }
    HANDLE hTok = NULL;
    if (!OpenProcessToken(hProc, TOKEN_DUPLICATE | TOKEN_QUERY, &hTok)) {
        LOG_WARN("OpenProcessToken(pid=%lu) failed err=%lu", pid, GetLastError());
        CloseHandle(hProc);
        return false;
    }
    HANDLE hDup = NULL;
    BOOL dupOk = DuplicateTokenEx(hTok, MAXIMUM_ALLOWED, NULL, SecurityIdentification,
                                  TokenPrimary, &hDup);
    DWORD dupErr = GetLastError();
    CloseHandle(hTok);
    CloseHandle(hProc);
    if (!dupOk || !hDup) {
        LOG_WARN("DuplicateTokenEx(pid=%lu) failed err=%lu", pid, dupErr);
        return false;
    }
    if (wantUIAccess && !SetTokenUIAccess(hDup)) {
        CloseHandle(hDup);
        return false;
    }
    *out = hDup;
    return true;
}

bool CurrentTokenIsLocalSystem() {
    HANDLE hToken = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) return false;
    SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
    PSID systemSid = NULL;
    bool isSystem = false;
    if (AllocateAndInitializeSid(&ntAuthority, 1, SECURITY_LOCAL_SYSTEM_RID,
                                 0, 0, 0, 0, 0, 0, 0, &systemSid)) {
        BOOL member = FALSE;
        if (CheckTokenMembership(hToken, systemSid, &member)) isSystem = (member != FALSE);
        FreeSid(systemSid);
    }
    CloseHandle(hToken);
    return isSystem;
}

bool CurrentTokenIsElevated() {
    HANDLE hToken = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) return false;
    TOKEN_ELEVATION te = {};
    DWORD len = 0;
    bool elevated = GetTokenInformation(hToken, TokenElevation, &te, sizeof(te), &len) &&
                    te.TokenIsElevated != 0;
    CloseHandle(hToken);
    return elevated;
}

bool SelfTokenHasUIAccess() {
    HANDLE hToken = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) return false;
    bool r = TokenHasUIAccessValue(hToken);
    CloseHandle(hToken);
    return r;
}

// ── 真实系统版本 ──────────────────────────────────────────
// minGW 的 winternl.h 未必给出 RTL_OSVERSIONINFOW，这里自定义同布局结构，运行时从 ntdll 取函数。
struct RTL_OSVERSIONINFOW_X {
    ULONG  dwOSVersionInfoSize;
    ULONG  dwMajorVersion;
    ULONG  dwMinorVersion;
    ULONG  dwBuildNumber;
    ULONG  dwPlatformId;
    WCHAR  szCSDVersion[128];
};
typedef LONG (WINAPI *RtlGetVersionFn)(RTL_OSVERSIONINFOW_X*);

RealOsVersion QueryRealOsVersion() {
    RealOsVersion v = { 0, 0, 0 };
    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    if (hNtdll) {
        RtlGetVersionFn fn = (RtlGetVersionFn)GetProcAddress(hNtdll, "RtlGetVersion");
        if (fn) {
            RTL_OSVERSIONINFOW_X vi = {};
            vi.dwOSVersionInfoSize = sizeof(vi);
            if (fn(&vi) == 0) {   // STATUS_SUCCESS
                v.major = vi.dwMajorVersion;
                v.minor = vi.dwMinorVersion;
                v.build = vi.dwBuildNumber;
                return v;
            }
        }
    }
    OSVERSIONINFOW ovi = {};
    ovi.dwOSVersionInfoSize = sizeof(ovi);
    if (GetVersionExW(&ovi)) {
        v.major = ovi.dwMajorVersion;
        v.minor = ovi.dwMinorVersion;
        v.build = ovi.dwBuildNumber;
    }
    return v;
}

// ── 启动 SYSTEM 辅助阶段用的令牌来源 ──────────────────────
struct TokenCandidate {
    DWORD       pid;
    DWORD       session;
    int         rank;      // 0=winlogon 1=lsass
    const char* name;
};

std::vector<TokenCandidate> CollectSystemTokenCandidates() {
    std::vector<TokenCandidate> sameSession, otherSession;
    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        LOG_ERROR("CreateToolhelp32Snapshot failed err=%lu", GetLastError());
        return sameSession;
    }
    PROCESSENTRY32W pe = {};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            int rank = -1;
            const char* name = NULL;
            if (_wcsicmp(pe.szExeFile, L"winlogon.exe") == 0)     { rank = 0; name = "winlogon.exe"; }
            else if (_wcsicmp(pe.szExeFile, L"lsass.exe") == 0)   { rank = 1; name = "lsass.exe"; }
            if (rank < 0) continue;
            DWORD sid = 0xFFFFFFFF;
            ProcessIdToSessionId(pe.th32ProcessID, &sid);
            TokenCandidate c = { pe.th32ProcessID, sid, rank, name };
            if (sid == mySession) sameSession.push_back(c);
            else                  otherSession.push_back(c);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    // winlogon 优先（Win8.1+ lsass 是 PPL，管理员打不开），同会话优先（保证窗口在用户桌面）
    auto byRank = [](const TokenCandidate& a, const TokenCandidate& b) { return a.rank < b.rank; };
    std::stable_sort(sameSession.begin(), sameSession.end(), byRank);
    std::stable_sort(otherSession.begin(), otherSession.end(), byRank);
    sameSession.insert(sameSession.end(), otherSession.begin(), otherSession.end());
    LOG_INFO("SYSTEM token candidates=%d (winlogon/lsass)", (int)sameSession.size());
    for (const auto& c : sameSession)
        LOG_INFO("  candidate %s pid=%lu session=%lu%s", c.name, c.pid, c.session,
                 c.session == mySession ? " (same session)" : "");
    return sameSession;
}

DWORD FindExplorerPid() {
    HWND hShell = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!hShell) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(hShell, &pid);
    return pid;
}

// ── 命令行拼接 / 拉起子进程 ───────────────────────────────
std::wstring QuoteArg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring r;
    r.push_back(L'"');
    size_t backslashes = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        wchar_t c = a[i];
        if (c == L'\\') { ++backslashes; continue; }
        if (c == L'"') {
            r.append(backslashes * 2 + 1, L'\\');
            r.push_back(L'"');
            backslashes = 0;
            continue;
        }
        r.append(backslashes, L'\\');
        backslashes = 0;
        r.push_back(c);
    }
    r.append(backslashes * 2, L'\\');
    r.push_back(L'"');
    return r;
}

bool GetOwnExePath(std::wstring& out) {
    wchar_t buf[kMaxExePath];
    DWORD n = GetModuleFileNameW(NULL, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (n == 0 || n >= (DWORD)(sizeof(buf) / sizeof(buf[0]))) return false;
    out.assign(buf, n);
    return true;
}

std::wstring BuildChildCommandLine(const std::vector<std::wstring>& userArgs, const std::wstring& extraFlag) {
    std::wstring exe;
    if (!GetOwnExePath(exe)) return std::wstring();
    std::wstring cmd = QuoteArg(exe);
    for (const std::wstring& a : userArgs) {
        cmd += L' ';
        cmd += QuoteArg(a);
    }
    if (!extraFlag.empty()) {
        cmd += L' ';
        cmd += extraFlag;
    }
    return cmd;
}

// 用指定主令牌在用户桌面（winsta0\default）拉起自身的新实例
bool LaunchSelfWithToken(HANDLE hToken, const std::vector<std::wstring>& userArgs,
                         const std::wstring& extraFlag, HANDLE* outProcess, DWORD* outPid) {
    if (outProcess) *outProcess = NULL;
    if (outPid) *outPid = 0;
    std::wstring cmd = BuildChildCommandLine(userArgs, extraFlag);
    if (cmd.empty()) {
        LOG_ERROR("LaunchSelfWithToken: cannot build command line (GetModuleFileName failed)");
        return false;
    }
    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.lpDesktop = const_cast<LPWSTR>(L"winsta0\\default");
    PROCESS_INFORMATION pi = {};
    SetLastError(ERROR_SUCCESS);
    if (!CreateProcessWithTokenW(hToken, LOGON_NETCREDENTIALS_ONLY, NULL, &cmd[0],
                                 NORMAL_PRIORITY_CLASS, NULL, NULL, &si, &pi)) {
        LOG_ERROR("CreateProcessWithTokenW failed err=%lu", GetLastError());
        return false;
    }
    LOG_INFO("CreateProcessWithTokenW ok pid=%lu", pi.dwProcessId);
    if (outPid) *outPid = pi.dwProcessId;
    if (outProcess) *outProcess = pi.hProcess;
    else            CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return true;
}

// ── 阶段 1：SYSTEM 辅助进程 ───────────────────────────────
int RunSystemHelperStage(const ParsedArgs& args) {
    LOG_INFO("UIA stage1(SYSTEM helper) begin hostPid=%lu", args.hostPid);
    bool dbg = EnablePrivilege(L"SeDebugPrivilege");
    bool imp = EnablePrivilege(L"SeImpersonatePrivilege");
    bool tcb = EnablePrivilege(L"SeTcbPrivilege");
    LOG_INFO("stage1 privileges: SeDebug=%d SeImpersonate=%d SeTcb=%d", (int)dbg, (int)imp, (int)tcb);
    if (!tcb) LOG_WARN("stage1: SeTcbPrivilege unavailable, SetTokenInformation(TokenUIAccess) may fail");

    HANDLE hTok = NULL;
    const char* src = "none";
    // 首选阶段 0 的管理员令牌：保留管理员权限、用户 HKCU 与网络凭据
    if (args.hostPid && MakePrimaryTokenFromPid(args.hostPid, true, &hTok)) {
        src = "host";
        LOG_INFO("stage1: UIAccess token source=host pid=%lu (admin token + UIAccess)", args.hostPid);
    } else {
        DWORD explorerPid = FindExplorerPid();
        if (explorerPid && MakePrimaryTokenFromPid(explorerPid, true, &hTok)) {
            src = "explorer";
            LOG_INFO("stage1: UIAccess token source=explorer pid=%lu (fallback, original sample path)", explorerPid);
        } else if (MakePrimaryTokenFromPid(GetCurrentProcessId(), true, &hTok)) {
            src = "self-system";
            LOG_INFO("stage1: UIAccess token source=self SYSTEM pid=%lu (last fallback)", GetCurrentProcessId());
        }
    }
    if (!hTok) {
        LOG_ERROR("stage1: unable to create a UIAccess token");
        return 101;
    }
    LOG_INFO("stage1: token ready (source=%s)", src);

    HANDLE hChild = NULL;
    DWORD childPid = 0;
    bool ok = LaunchSelfWithToken(hTok, args.user, kFlagFinal, &hChild, &childPid);
    CloseHandle(hTok);
    if (hChild) CloseHandle(hChild);
    if (!ok) {
        LOG_ERROR("stage1: launch final UIAccess process failed");
        return 102;
    }
    LOG_INFO("stage1: final UIAccess process pid=%lu started", childPid);
    return 0;   // 退出码 0 = 交棒成功，阶段 0 据此退出
}

// ── 阶段 0（管理员）：借 SYSTEM 令牌当跳板 ────────────────
bool TryAdminStage(const ParsedArgs& args) {
    LOG_INFO("UIA stage0(admin) begin");
    EnablePrivilege(L"SeDebugPrivilege");
    EnablePrivilege(L"SeImpersonatePrivilege");

    std::vector<TokenCandidate> candidates = CollectSystemTokenCandidates();
    if (candidates.empty()) {
        LOG_ERROR("stage0: no winlogon.exe/lsass.exe found");
        return false;
    }
    std::wstring sysArg = std::wstring(kFlagSysPrefix) + std::to_wstring((unsigned long)GetCurrentProcessId());

    for (const TokenCandidate& c : candidates) {
        HANDLE hSysTok = NULL;
        if (!MakePrimaryTokenFromPid(c.pid, false, &hSysTok)) {
            LOG_WARN("stage0: cannot duplicate token of %s pid=%lu", c.name, c.pid);
            continue;
        }
        HANDLE hHelper = NULL;
        DWORD helperPid = 0;
        bool launched = LaunchSelfWithToken(hSysTok, args.user, sysArg, &hHelper, &helperPid);
        CloseHandle(hSysTok);
        if (!launched) {
            LOG_WARN("stage0: launch SYSTEM helper via %s pid=%lu failed", c.name, c.pid);
            continue;
        }
        LOG_INFO("stage0: SYSTEM helper pid=%lu started via %s pid=%lu, waiting...",
                 helperPid, c.name, c.pid);
        DWORD wr = WaitForSingleObject(hHelper, kHelperWaitMs);
        DWORD exitCode = 0xFFFFFFFF;
        if (wr == WAIT_OBJECT_0) GetExitCodeProcess(hHelper, &exitCode);
        CloseHandle(hHelper);
        if (wr == WAIT_OBJECT_0 && exitCode == 0) {
            LOG_INFO("stage0: helper handed over to UIAccess process, exit current instance");
            return true;
        }
        LOG_ERROR("stage0: helper failed (wait=%lu exit=%lu), fallback to normal topmost", wr, exitCode);
        return false;
    }
    LOG_ERROR("stage0: failed to launch SYSTEM helper with any token candidate");
    return false;
}

// ── 普通用户（UAC 开启且未提权）：runas 提权一次再走阶段 0 ──
bool TryElevateSelf(const ParsedArgs& args) {
    std::wstring exe;
    if (!GetOwnExePath(exe)) {
        LOG_ERROR("elevate: GetModuleFileName failed");
        return false;
    }
    std::wstring params;
    for (const std::wstring& a : args.user) {
        if (!params.empty()) params += L' ';
        params += QuoteArg(a);
    }
    if (!params.empty()) params += L' ';
    params += kFlagElevated;

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    SetLastError(ERROR_SUCCESS);
    BOOL ok = ShellExecuteExW(&sei);
    DWORD err = GetLastError();
    if (sei.hProcess) CloseHandle(sei.hProcess);
    if (!ok) {
        LOG_WARN("elevate: ShellExecuteEx(runas) failed err=%lu", err);
        return false;
    }
    LOG_INFO("elevate: elevated instance launched");
    return true;
}

} // namespace

// ── 对外接口 ──────────────────────────────────────────────
RealOsVersion GetRealOsVersion() {
    return QueryRealOsVersion();
}

bool IsZOrderBandSupported() {
    RealOsVersion v = GetRealOsVersion();
    // Windows 8 (6.2) 起才有 ZBID_* 分层；Win7 及以下、或版本号拿不到时一律按“无分层”处理
    return (v.major > 6) || (v.major == 6 && v.minor >= 2);
}

bool IsCurrentProcessUIAccess() {
    return SelfTokenHasUIAccess();
}

std::string GetUiaTopmostStatusText() {
    if (!IsZOrderBandSupported()) return AS("普通置顶（系统无 Z 序分层）");
    if (IsCurrentProcessUIAccess()) return AS("UIAccess Z序置顶（ZBID_UIACCESS）");
    return AS("普通置顶（未取得 UIAccess）");
}

int UiaTopmostStartup(const std::vector<std::wstring>& rawArgs) {
    ParsedArgs args = ParseArgs(rawArgs);
    RealOsVersion ver = GetRealOsVersion();
    bool bandSupported = IsZOrderBandSupported();
    bool hasUia        = IsCurrentProcessUIAccess();
    bool isSystem      = CurrentTokenIsLocalSystem();
    bool isElevated    = CurrentTokenIsElevated();

    LOG_INFO("UIA startup: OS=%lu.%lu.%lu zband=%d tokenUIA=%d system=%d elevated=%d helper=%d hostPid=%lu final=%d elevatedFlag=%d",
             ver.major, ver.minor, ver.build, (int)bandSupported, (int)hasUia, (int)isSystem,
             (int)isElevated, (int)args.sysHelper, args.hostPid, (int)args.finalFlag, (int)args.elevatedFlag);

    // 阶段 1：SYSTEM 辅助进程，做完就带着退出码结束
    if (args.sysHelper) {
        return RunSystemHelperStage(args);
    }

    // 阶段 2：最终进程，UIAccess 已就绪（哪怕标志异常也不再重启，避免死循环）
    if (args.finalFlag) {
        LOG_INFO("UIA final stage reached: tokenUIAccess=%d", (int)hasUia);
        return -1;
    }

    // 版本判断：先看这个 Windows 版本有没有 Z 序分层，有分层才值得去拿 UIAccess
    if (!bandSupported) {
        LOG_INFO("OS %lu.%lu has no z-order bands (need Win8/6.2+): plain topmost is already top, skip UIAccess relaunch",
                 ver.major, ver.minor);
        return -1;
    }
    if (hasUia) {
        LOG_INFO("process already has TokenUIAccess, skip relaunch");
        return -1;
    }

    // 已经是 SYSTEM（例如 -s 启动，或由 -s 拉起）：直接给自身令牌副本开 UIAccess 后重启
    if (isSystem) {
        EnablePrivilege(L"SeDebugPrivilege");
        EnablePrivilege(L"SeImpersonatePrivilege");
        EnablePrivilege(L"SeTcbPrivilege");
        HANDLE hTok = NULL;
        if (MakePrimaryTokenFromPid(GetCurrentProcessId(), true, &hTok)) {
            HANDLE hChild = NULL;
            DWORD childPid = 0;
            bool ok = LaunchSelfWithToken(hTok, args.user, kFlagFinal, &hChild, &childPid);
            CloseHandle(hTok);
            if (hChild) CloseHandle(hChild);
            if (ok) {
                LOG_INFO("SYSTEM->UIAccess relaunch ok: final pid=%lu", childPid);
                return 0;
            }
        }
        LOG_WARN("SYSTEM stage could not enable UIAccess, fallback to normal topmost");
        return -1;
    }

    // 管理员：SYSTEM 辅助进程 → 管理员令牌副本 + UIAccess
    if (isElevated) {
        if (TryAdminStage(args)) return 0;
        LOG_WARN("admin stage failed, fallback to normal topmost");
        return -1;
    }

    // 普通用户（UAC 开启且未提权）：尝试 runas 提权一次，由提权后的实例继续上面的流程
    if (!args.elevatedFlag) {
        if (TryElevateSelf(args)) return 0;
        LOG_WARN("not elevated and elevation not granted, fallback to normal topmost");
    } else {
        LOG_WARN("--uia-elevated present but token is still not elevated, fallback to normal topmost");
    }
    return -1;
}
