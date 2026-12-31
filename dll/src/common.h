// ============================================================================
//  common.h —— 极域工具包 V1.3.2 海豹魔改版 注入 DLL 公共头
//  提供：统一日志（写 %TEMP%）、hook 安装线程骨架、通用工具函数
//  License: MIT
// ============================================================================
#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>
#include "MinHook.h"

// ---------- 日志：%TEMP%\<文件名> ----------
static inline void MwtLog(const wchar_t* fileName, const char* fmt, ...) {
    wchar_t dir[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, dir)) return;
    wchar_t path[MAX_PATH];
    _snwprintf(path, MAX_PATH, L"%s%s", dir, fileName);
    HANDLE h = CreateFileW(path, FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    SetFilePointer(h, 0, NULL, FILE_END);
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    int n = _vsnprintf(buf, sizeof(buf) - 1, fmt, ap);
    va_end(ap);
    if (n > 0) {
        buf[n] = '\0';
        DWORD written;
        WriteFile(h, buf, (DWORD)n, &written, NULL);
    }
    CloseHandle(h);
}

// ---------- 时间戳 ----------
static inline void MwtNow(char* out, size_t cap) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    _snprintf_s(out, cap, _TRUNCATE, "%04d-%02d-%02d %02d:%02d:%02d.%03d",
                st.wYear, st.wMonth, st.wDay,
                st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

// ---------- 断言式 hook 创建（返回是否成功） ----------
static inline BOOL MwtHookApi(LPCWSTR mod, LPCSTR api, LPVOID detour, LPVOID* orig) {
    return MH_CreateHookApi(mod, api, detour, orig) == MH_OK;
}
