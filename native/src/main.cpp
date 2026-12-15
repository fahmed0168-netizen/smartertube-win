// SmarterTube for Windows - native build.
//
// A Win32 program: the interface is drawn with GDI, YouTube data comes from
// yt-dlp and YouTube's own InnerTube API, and video is played by mpv embedded
// as a child window so it sits inside this window instead of opening its own.
#include <windows.h>
#include <gdiplus.h>

#include <cstdio>
#include <string>
#include <vector>

#include "data.h"
#include "task.h"
#include "ui.h"
#include "util.h"

namespace {
ULONG_PTR g_gdiplusToken = 0;

void startGdiplus() {
    Gdiplus::GdiplusStartupInput input;
    Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr);
}

void stopGdiplus() {
    if (g_gdiplusToken) {
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        g_gdiplusToken = 0;
    }
}

void attachConsoleIfAsked() {
    // Running from a terminal with --console shows the log live; normally the
    // program is a plain window with no console.
    if (wcsstr(GetCommandLineW(), L"--console")) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) {
            freopen("CONOUT$", "w", stdout);
            freopen("CONOUT$", "w", stderr);
        }
    }
}
} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int showCmd) {
    SetProcessDPIAware();
    attachConsoleIfAsked();

    ensureDataDirs();
    logLine("SmarterTube native starting");

    loadSettings();

    // Debug aid: parse a saved InnerTube response and print what came out.
    if (wcsstr(GetCommandLineW(), L"--parse-feed")) {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        std::string path;
        for (int i = 0; i < argc; ++i) {
            if (wcsncmp(argv[i], L"--parse-feed", 12) == 0 && i + 1 < argc) path = wideToUtf8(argv[i + 1]);
        }
        if (!path.empty()) {
            std::string raw;
            HANDLE h = CreateFileW(utf8ToWide(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                char buf[8192];
                DWORD got = 0;
                while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got > 0) raw.append(buf, got);
                CloseHandle(h);
            }
            std::vector<VideoItem> items = parseFeedJson(raw);
            printf("parsed %d items from %s\n", (int)items.size(), path.c_str());
            for (size_t i = 0; i < items.size() && i < 4; ++i) {
                printf("  %s | %s | %s | %ds | %lld views\n", items[i].id.c_str(), items[i].title.c_str(),
                       items[i].channel.c_str(), items[i].duration, items[i].views);
            }
            return 0;
        }
    }

    startGdiplus();

    HWND hwnd = uiCreateWindow(inst, showCmd);
    if (!hwnd) {
        logLine("window creation failed");
        stopGdiplus();
        return 1;
    }

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    stopGdiplus();
    logLine("SmarterTube native exiting");
    return 0;
}
