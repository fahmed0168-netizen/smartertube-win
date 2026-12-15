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
//
// The pipe handle is opened for overlapped I/O and every command carries a
// request id that mpv echoes back. A blocking ReadFile on a synchronous pipe
// handle starves WriteFile on the same handle, which is why the earlier build
// started mpv but never managed to send it anything.
class MpvIpc {
public:
    ~MpvIpc() { close(); }

    bool connect(const std::wstring& pipePath, int timeoutMs = 8000);
    void close();
    bool alive() const { return pipe_ != nullptr; }

    // Sends one command and waits for mpv's reply. Returns false if the write
    // failed, mpv answered with an error, or no reply came in time.
    // err receives a human readable reason, data receives mpv's "data" field.
    bool cmd(const std::vector<std::string>& args, std::string* err = nullptr, std::string* data = nullptr,
             int timeoutMs = 5000);

private:
    void* pipe_ = nullptr;
    void* thread_ = nullptr;
    volatile bool stop_ = false;
    void* replies_ = nullptr; // std::map<long long, std::string>
    long long nextId_ = 1;

    static unsigned long __stdcall readerThunk(void* self);
    void readerLoop();
    void handleLine(const std::string& line);
};
