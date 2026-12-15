#include "task.h"

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace {

std::mutex g_workMutex;
std::condition_variable g_workCv;
std::deque<std::function<void()>> g_work;
bool g_started = false;

std::mutex g_uiMutex;
std::deque<std::function<void()>> g_ui;
HWND g_hwnd = nullptr;

void ensurePool() {
    if (g_started) return;
    g_started = true;
    unsigned n = std::thread::hardware_concurrency();
    if (n < 2) n = 2;
    if (n > 4) n = 4;
    for (unsigned i = 0; i < n; ++i) {
        std::thread([] {
            for (;;) {
                std::function<void()> job;
                {
                    std::unique_lock<std::mutex> lock(g_workMutex);
                    g_workCv.wait(lock, [] { return !g_work.empty(); });
                    job = std::move(g_work.front());
                    g_work.pop_front();
                }
                if (job) job();
            }
        }).detach();
    }
}

} // namespace

void workPost(std::function<void()> fn) {
    ensurePool();
    {
        std::lock_guard<std::mutex> lock(g_workMutex);
        g_work.push_back(std::move(fn));
    }
    g_workCv.notify_one();
}

void uiSetWindow(void* hwnd) { g_hwnd = (HWND)hwnd; }

void uiPost(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(g_uiMutex);
        g_ui.push_back(std::move(fn));
    }
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_DISPATCH, 0, 0);
}

void uiRunPending() {
    for (;;) {
        std::function<void()> fn;
        {
            std::lock_guard<std::mutex> lock(g_uiMutex);
            if (g_ui.empty()) return;
            fn = std::move(g_ui.front());
            g_ui.pop_front();
        }
        if (fn) fn();
    }
}
