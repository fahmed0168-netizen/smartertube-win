// HTTP, child processes and mpv's control pipe.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

struct HttpResult {
    bool ok = false;
    int status = 0;
    std::string body;
    std::string error;
};

using Headers = std::vector<std::pair<std::wstring, std::wstring>>;

HttpResult httpRequest(const std::wstring& method, const std::wstring& url, const std::string& body,
                       const Headers& headers, int timeoutMs = 30000);

struct ProcResult {
    bool started = false;
    bool timedOut = false;
    int exitCode = -1;
    std::string out; // stdout and stderr merged, in order
};

// Runs a command line and collects its output. No console window appears.
ProcResult runProcess(const std::wstring& cmdline, int timeoutMs);

// One mpv instance controlled over its JSON IPC pipe.
class MpvIpc {
public:
    ~MpvIpc() { close(); }
    bool connect(const std::wstring& pipePath, int timeoutMs = 8000);
    void close();
    bool alive() const { return pipe_ != (void*)(intptr_t)-1; }
    // Sends one command, e.g. cmd({"loadfile","https://...","replace"}).
    bool cmd(const std::vector<std::string>& args);

private:
    void* pipe_ = (void*)(intptr_t)-1;
    void* thread_ = nullptr;
    volatile bool stop_ = false;
    static unsigned long __stdcall readerThunk(void* self);
    void readerLoop();
};
