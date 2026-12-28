#include "psp_log.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <mutex>

namespace psp {
namespace {

std::mutex g_mutex;
HANDLE g_file = INVALID_HANDLE_VALUE;
std::wstring g_file_path;
std::wstring g_file_name = L"psp.log";
std::wstring g_explicit_dir;
bool g_configured = false;

bool ensure_parent_dir(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return true;
    std::wstring dir = path.substr(0, pos);
    // Create all components (ignore "already exists").
    for (size_t i = 0; i < dir.size(); ++i) {
        if (dir[i] == L'\\' || dir[i] == L'/') {
            if (i == 0 || (i == 2 && dir[1] == L':')) continue;
            std::wstring part = dir.substr(0, i);
            CreateDirectoryW(part.c_str(), nullptr);
        }
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return true;
}

void open_locked() {
    if (g_file != INVALID_HANDLE_VALUE) return;

    std::wstring dir = g_explicit_dir;
    if (dir.empty()) {
        wchar_t buf[1024];
        const DWORD n = GetEnvironmentVariableW(L"PSP_LOG_DIR", buf, 1024);
        if (n > 0 && n < 1024) {
            dir.assign(buf, n);
        }
    }
    if (dir.empty()) {
        wchar_t buf[1024];
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, 1024);
        if (n > 0 && n < 1024) {
            dir.assign(buf, n);
            dir += L"\\PSPDeskPortal\\logs";
        } else {
            dir = L"logs";
        }
    }

    g_file_path = dir;
    if (!g_file_path.empty() && g_file_path.back() != L'\\' && g_file_path.back() != L'/') g_file_path += L'\\';
    g_file_path += g_file_name;

    ensure_parent_dir(g_file_path);
    g_file = CreateFileW(g_file_path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

}  // namespace

void log_init(const wchar_t* fileName, const wchar_t* explicitLogDir) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (fileName && *fileName) g_file_name = fileName;
    if (explicitLogDir && *explicitLogDir) g_explicit_dir = explicitLogDir;
    g_configured = true;
}

std::wstring log_file_path() {
    std::lock_guard<std::mutex> lock(g_mutex);
    open_locked();
    return g_file_path;
}

void log_vprintf(const char* fmt, va_list ap) {
    char body[2048];
    _vsnprintf_s(body, sizeof(body), _TRUNCATE, fmt, ap);

    SYSTEMTIME st;
    GetLocalTime(&st);

    char line[2300];
    const int len = _snprintf_s(line, sizeof(line), _TRUNCATE, "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [pid %lu tid %lu] %s\n",
                                (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay, (unsigned)st.wHour,
                                (unsigned)st.wMinute, (unsigned)st.wSecond, (unsigned)st.wMilliseconds,
                                (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId(), body);
    if (len <= 0) return;

    std::lock_guard<std::mutex> lock(g_mutex);
    open_locked();
    if (g_file != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_file, line, (DWORD)len, &written, nullptr);
    }
}

void log_printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    log_vprintf(fmt, ap);
    va_end(ap);
}

}  // namespace psp
