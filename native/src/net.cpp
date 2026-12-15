#include "net.h"

#include <windows.h>
#include <winhttp.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <map>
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

namespace {
struct ReplyBox {
    std::mutex mutex;
    std::condition_variable cv;
    std::map<long long, std::string> lines;
};
} // namespace

bool MpvIpc::connect(const std::wstring& pipePath, int timeoutMs) {
    close();
    if (!replies_) replies_ = new ReplyBox;

    DWORD start = GetTickCount();
    for (;;) {
        HANDLE h = CreateFileW(pipePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                               FILE_FLAG_OVERLAPPED, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            pipe_ = (void*)h;
            stop_ = false;
            thread_ = (void*)CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)&MpvIpc::readerThunk, this, 0,
                                          nullptr);
            logLine("mpv pipe connected");
            // Prove the channel works before anything depends on it.
            std::string err, data;
            if (cmd({"get_property", "idle"}, &err, &data, 5000)) {
                logLine("mpv pipe answered (idle=%s)", data.c_str());
                return true;
            }
            logLine("mpv pipe opened but did not answer: %s", err.c_str());
            return true; // the pipe is open; the caller will see command errors
        }
        if ((int)(GetTickCount() - start) > timeoutMs) return false;
        Sleep(80);
    }
}

void MpvIpc::close() {
    stop_ = true;
    if (pipe_) {
        CancelIoEx((HANDLE)pipe_, nullptr);
        CloseHandle((HANDLE)pipe_);
        pipe_ = nullptr;
    }
    if (thread_) {
        WaitForSingleObject((HANDLE)thread_, 1000);
        CloseHandle((HANDLE)thread_);
        thread_ = nullptr;
    }
}

unsigned long __stdcall MpvIpc::readerThunk(void* self) {
    ((MpvIpc*)self)->readerLoop();
    return 0;
}

void MpvIpc::readerLoop() {
    std::string acc;
    while (!stop_) {
        if (!pipe_) break;
        char buf[4096];
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        DWORD got = 0;
        BOOL ok = ReadFile((HANDLE)pipe_, buf, sizeof buf, &got, &ov);
        if (!ok) {
            DWORD e = GetLastError();
            if (e == ERROR_IO_PENDING) {
                DWORD w = WaitForSingleObject(ov.hEvent, 200);
                if (w != WAIT_OBJECT_0) {
                    CancelIoEx((HANDLE)pipe_, &ov);
                    CloseHandle(ov.hEvent);
                    continue;
                }
                if (!GetOverlappedResult((HANDLE)pipe_, &ov, &got, FALSE)) {
                    CloseHandle(ov.hEvent);
                    break;
                }
            } else {
                CloseHandle(ov.hEvent);
                break;
            }
        }
        CloseHandle(ov.hEvent);
        if (got == 0) {
            Sleep(20);
            continue;
        }
        acc.append(buf, got);
        size_t nl;
        while ((nl = acc.find('\n')) != std::string::npos) {
            std::string line = acc.substr(0, nl);
            acc.erase(0, nl + 1);
            handleLine(line);
        }
        if (acc.size() > 65536) acc.clear();
    }
}

void MpvIpc::handleLine(const std::string& line) {
    ReplyBox* box = (ReplyBox*)replies_;
    if (!box || line.empty()) return;
    JVal v;
    if (!jsonParse(line, v)) return;
    const JVal* rid = v.get("request_id");
    if (!rid || rid->type != JVal::Num) return;
    std::lock_guard<std::mutex> lock(box->mutex);
    box->lines[(long long)rid->num] = line;
    box->cv.notify_all();
}

bool MpvIpc::cmd(const std::vector<std::string>& args, std::string* err, std::string* data, int timeoutMs) {
    if (!pipe_) {
        if (err) *err = "player is not running";
        return false;
    }
    long long id = nextId_++;
    std::string line = "{\"command\":[";
    for (size_t i = 0; i < args.size(); ++i) {
        if (i) line += ",";
        line += "\"" + jsonEscape(args[i]) + "\"";
    }
    line += "],\"request_id\":" + std::to_string(id) + "}\n";

    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD written = 0;
    BOOL ok = WriteFile((HANDLE)pipe_, line.data(), (DWORD)line.size(), &written, &ov);
    if (!ok) {
        DWORD e = GetLastError();
        if (e == ERROR_IO_PENDING) {
            ok = GetOverlappedResult((HANDLE)pipe_, &ov, &written, TRUE);
        } else {
            CloseHandle(ov.hEvent);
            if (err) *err = "write failed (" + std::to_string(e) + ")";
            logLine("mpv command failed to send: %s", args.empty() ? "" : args[0].c_str());
            return false;
        }
    }
    CloseHandle(ov.hEvent);
    if (!ok || written != line.size()) {
        if (err) *err = "write incomplete";
        logLine("mpv command write incomplete: %s", args.empty() ? "" : args[0].c_str());
        return false;
    }

    ReplyBox* box = (ReplyBox*)replies_;
    if (!box) {
        if (err) *err = "no reply channel";
        return false;
    }
    std::string reply;
    {
        std::unique_lock<std::mutex> lock(box->mutex);
        if (!box->cv.wait_for(lock, std::chrono::milliseconds(timeoutMs),
                              [&] { return box->lines.count(id) > 0; })) {
            if (err) *err = "the player did not answer";
            logLine("mpv command timed out: %s", args.empty() ? "" : args[0].c_str());
            return false;
        }
        reply = box->lines[id];
        box->lines.erase(id);
    }

    JVal r;
    std::string result = "unknown";
    if (jsonParse(reply, r)) {
        if (const JVal* e = r.get("error")) {
            if (e->type == JVal::Str) result = e->str;
        }
        if (data) {
            if (const JVal* d = r.get("data")) {
                if (d->type == JVal::Str) *data = d->str;
                else if (d->type == JVal::Num) *data = std::to_string((long long)d->num);
                else if (d->type == JVal::Bool) *data = d->b ? "yes" : "no";
            }
        }
    }
    bool good = (result == "success");
    if (!good && err) *err = result;
    logLine("mpv command %s -> %s", args.empty() ? "" : args[0].c_str(), result.c_str());
    return good;
}
