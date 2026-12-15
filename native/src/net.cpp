#include "net.h"

#include <windows.h>
#include <winhttp.h>

#include <cstdint>
#include <cstdio>
#include <mutex>

#include "json.h"
#include "util.h"

namespace {

std::wstring hostOf(const std::wstring& url, INTERNET_PORT& port, std::wstring& path, bool& https) {
    std::wstring u = url;
    https = true;
    size_t schemeEnd = u.find(L"://");
    if (schemeEnd != std::wstring::npos) {
        std::wstring scheme = u.substr(0, schemeEnd);
        https = (scheme != L"http");
        u = u.substr(schemeEnd + 3);
    }
    size_t slash = u.find(L'/');
    std::wstring hostPort = (slash == std::wstring::npos) ? u : u.substr(0, slash);
    path = (slash == std::wstring::npos) ? L"/" : u.substr(slash);
    port = https ? INTERNET_DEFAULT_HTTPS_PORT : INTERNET_DEFAULT_HTTP_PORT;
    size_t colon = hostPort.find(L':');
    if (colon != std::wstring::npos) {
        port = (INTERNET_PORT)_wtoi(hostPort.substr(colon + 1).c_str());
        hostPort = hostPort.substr(0, colon);
    }
    return hostPort;
}

} // namespace

HttpResult httpRequest(const std::wstring& method, const std::wstring& url, const std::string& body,
                       const Headers& headers, int timeoutMs) {
    HttpResult r;
    INTERNET_PORT port = 0;
    std::wstring path;
    bool https = true;
    std::wstring host = hostOf(url, port, path, https);
    if (host.empty()) {
        r.error = "bad url";
        return r;
    }

    HINTERNET session = WinHttpOpen(L"SmarterTubeWin/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        r.error = "WinHttpOpen failed";
        return r;
    }
    WinHttpSetTimeouts(session, timeoutMs, timeoutMs, timeoutMs, timeoutMs);

    HINTERNET conn = WinHttpConnect(session, host.c_str(), port, 0);
    if (!conn) {
        r.error = "connect failed";
        WinHttpCloseHandle(session);
        return r;
    }
    DWORD flags = https ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(conn, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) {
        r.error = "open request failed";
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        return r;
    }

    std::wstring headerBlock;
    for (const auto& h : headers) {
        headerBlock += h.first + L": " + h.second + L"\r\n";
    }
    headerBlock += L"Accept: application/json\r\n";
    if (!body.empty()) headerBlock += L"Content-Type: application/json\r\n";

    BOOL sent = WinHttpSendRequest(req, headerBlock.c_str(), (DWORD)headerBlock.size(),
                                   body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)body.data(),
                                   (DWORD)body.size(), (DWORD)body.size(), 0);
    if (!sent) {
        r.error = "send failed (" + std::to_string(GetLastError()) + ")";
    } else if (!WinHttpReceiveResponse(req, nullptr)) {
        r.error = "receive failed (" + std::to_string(GetLastError()) + ")";
    } else {
        DWORD status = 0, len = sizeof status;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &len, WINHTTP_NO_HEADER_INDEX);
        r.status = (int)status;
        std::string data;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail)) break;
            if (avail == 0) break;
            if (avail > 4u * 1024 * 1024) avail = 4u * 1024 * 1024;
            size_t old = data.size();
            data.resize(old + avail);
            DWORD read = 0;
            if (!WinHttpReadData(req, &data[old], avail, &read)) {
                data.resize(old);
                break;
            }
            data.resize(old + read);
            if (read == 0) break;
        }
        r.body = std::move(data);
        r.ok = (r.status >= 200 && r.status < 300);
        if (!r.ok) r.error = "HTTP " + std::to_string(r.status);
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return r;
}

ProcResult runProcess(const std::wstring& cmdline, int timeoutMs) {
    ProcResult res;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof sa;
    sa.bInheritHandle = TRUE;

    HANDLE readEnd = nullptr, writeEnd = nullptr;
    if (!CreatePipe(&readEnd, &writeEnd, &sa, 0)) return res;
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writeEnd;
    si.hStdError = writeEnd;
    si.hStdInput = nullptr;

    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = cmdline;
    BOOL ok = CreateProcessW(nullptr, &mutableCmd[0], nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr, &si, &pi);
    CloseHandle(writeEnd);
    if (!ok) {
        CloseHandle(readEnd);
        logLine("CreateProcess failed (%lu) for: %s", GetLastError(), wideToUtf8(cmdline).c_str());
        return res;
    }
    res.started = true;

    std::string collected;
    DWORD start = GetTickCount();
    bool running = true;
    while (running) {
        DWORD avail = 0;
        if (PeekNamedPipe(readEnd, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char buf[8192];
            DWORD got = 0;
            DWORD want = avail < sizeof buf ? avail : (DWORD)sizeof buf;
            if (ReadFile(readEnd, buf, want, &got, nullptr) && got > 0) {
                collected.append(buf, got);
                if (collected.size() > 8u * 1024 * 1024) break;
            }
        } else {
            DWORD wait = WaitForSingleObject(pi.hProcess, 25);
            if (wait == WAIT_OBJECT_0) {
                // Drain whatever is left.
                for (;;) {
                    char buf[8192];
                    DWORD got = 0;
                    if (!ReadFile(readEnd, buf, sizeof buf, &got, nullptr) || got == 0) break;
                    collected.append(buf, got);
                }
                running = false;
            }
        }
        if ((int)(GetTickCount() - start) > timeoutMs) {
            TerminateProcess(pi.hProcess, 1);
            res.timedOut = true;
            running = false;
        }
    }

    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    res.exitCode = (int)code;
    res.out = std::move(collected);
    CloseHandle(readEnd);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return res;
}

// --- mpv IPC --------------------------------------------------------------

bool MpvIpc::connect(const std::wstring& pipePath, int timeoutMs) {
    close();
    DWORD start = GetTickCount();
    for (;;) {
        HANDLE h = CreateFileW(pipePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0,
                               nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            pipe_ = (void*)h;
            stop_ = false;
            thread_ = (void*)CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)&MpvIpc::readerThunk, this, 0,
                                          nullptr);
            logLine("mpv pipe connected");
            return true;
        }
        if ((int)(GetTickCount() - start) > timeoutMs) return false;
        Sleep(80);
    }
}

void MpvIpc::close() {
    stop_ = true;
    if (pipe_ != (void*)(intptr_t)-1) {
        CloseHandle((HANDLE)pipe_);
        pipe_ = (void*)(intptr_t)-1;
    }
    if (thread_) {
        WaitForSingleObject((HANDLE)thread_, 500);
        CloseHandle((HANDLE)thread_);
        thread_ = nullptr;
    }
}

unsigned long __stdcall MpvIpc::readerThunk(void* self) {
    ((MpvIpc*)self)->readerLoop();
    return 0;
}

void MpvIpc::readerLoop() {
    // Drain replies so mpv never blocks writing them.
    std::string buf;
    for (;;) {
        if (stop_ || pipe_ == (void*)(intptr_t)-1) break;
        char chunk[1024];
        DWORD got = 0;
        if (!ReadFile((HANDLE)pipe_, chunk, sizeof chunk, &got, nullptr) || got == 0) {
            Sleep(20);
            continue;
        }
        buf.append(chunk, got);
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            buf.erase(0, nl + 1);
        }
        if (buf.size() > 65536) buf.clear();
    }
}

bool MpvIpc::cmd(const std::vector<std::string>& args) {
    if (pipe_ == (void*)(intptr_t)-1) return false;
    std::string line = "{\"command\":[";
    for (size_t i = 0; i < args.size(); ++i) {
        if (i) line += ",";
        line += "\"" + jsonEscape(args[i]) + "\"";
    }
    line += "]}\n";
    DWORD written = 0;
    BOOL ok = WriteFile((HANDLE)pipe_, line.data(), (DWORD)line.size(), &written, nullptr);
    if (!ok) logLine("mpv pipe write failed (%lu)", GetLastError());
    return ok != FALSE;
}
