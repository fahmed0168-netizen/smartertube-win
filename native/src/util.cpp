#include "util.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <vector>

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string wideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

namespace {
std::wstring g_appDir;
std::wstring g_dataDir;
std::mutex g_logMutex;
} // namespace

const std::wstring& appDir() {
    if (g_appDir.empty()) {
        wchar_t buf[MAX_PATH * 2];
        DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof buf / sizeof buf[0]));
        std::wstring path(buf, n);
        size_t slash = path.find_last_of(L'\\');
        g_appDir = (slash == std::wstring::npos) ? L"." : path.substr(0, slash);
    }
    return g_appDir;
}

const std::wstring& dataDir() {
    if (g_dataDir.empty()) {
        wchar_t buf[MAX_PATH * 2];
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, (DWORD)(sizeof buf / sizeof buf[0]));
        if (n > 0) {
            g_dataDir = std::wstring(buf, n) + L"\\SmarterTubeWin";
        } else {
            g_dataDir = appDir() + L"\\data";
        }
    }
    return g_dataDir;
}

void ensureDataDirs() {
    std::wstring dirs[] = {dataDir(), dataDir() + L"\\logs", dataDir() + L"\\thumbs"};
    for (const auto& d : dirs) {
        CreateDirectoryW(d.c_str(), nullptr);
    }
}

std::string formatTimeNow() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    char buf[64];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02d %02d:%02d:%02d", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
    return buf;
}

void logLine(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    char msg[4096];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);

    std::string line = formatTimeNow() + "  " + msg + "\n";
    std::wstring path = dataDir() + L"\\logs\\app.log";
    HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(h, line.data(), (DWORD)line.size(), &written, nullptr);
        CloseHandle(h);
    }
    OutputDebugStringA(line.c_str());
}
