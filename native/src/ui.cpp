#include "ui.h"

#include <windows.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cwchar>
#include <map>
#include <mutex>
#include <mutex>
#include <string>
#include <vector>

#include "json.h"
#include "net.h"
#include "task.h"
#include "util.h"

using namespace Gdiplus;

// ---------------------------------------------------------------------------
// Theme and small drawing helpers
// ---------------------------------------------------------------------------

namespace {

struct Theme {
    COLORREF bg = RGB(15, 17, 21);
    COLORREF panel = RGB(23, 26, 33);
    COLORREF panel2 = RGB(30, 34, 43);
    COLORREF line = RGB(38, 43, 54);
    COLORREF text = RGB(232, 236, 243);
    COLORREF muted = RGB(152, 162, 179);
    COLORREF accent = RGB(255, 77, 77);
    COLORREF ok = RGB(62, 207, 142);
    COLORREF warn = RGB(255, 176, 32);
} T;

int g_dpi = 96;
int S(int px) { return MulDiv(px, g_dpi, 96); }

struct Fonts {
    HFONT h1 = nullptr;      // brand
    HFONT card = nullptr;    // card title
    HFONT body = nullptr;    // normal text
    HFONT small = nullptr;   // captions
    HFONT code = nullptr;    // device code
    HFONT btn = nullptr;     // button labels
} F;

void destroyFonts() {
    HFONT* all[] = {&F.h1, &F.card, &F.body, &F.small, &F.code, &F.btn};
    for (HFONT* f : all) {
        if (*f) {
            DeleteObject(*f);
            *f = nullptr;
        }
    }
}

void makeFonts() {
    destroyFonts();
    auto mk = [](int px, int weight, const wchar_t* face) {
        return CreateFontW(-S(px), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                           CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
    };
    F.h1 = mk(19, FW_BOLD, L"Segoe UI");
    F.card = mk(14, FW_SEMIBOLD, L"Segoe UI");
    F.body = mk(14, FW_NORMAL, L"Segoe UI");
    F.small = mk(12, FW_NORMAL, L"Segoe UI");
    F.code = mk(30, FW_BOLD, L"Consolas");
    F.btn = mk(13, FW_NORMAL, L"Segoe UI");
}

void fillRect(HDC dc, const RECT& r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

void roundRect(HDC dc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
    HBRUSH b = CreateSolidBrush(fill);
    HPEN p = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldB = SelectObject(dc, b);
    HGDIOBJ oldP = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, oldB);
    SelectObject(dc, oldP);
    DeleteObject(b);
    DeleteObject(p);
}

void textOut(HDC dc, const std::wstring& s, RECT r, HFONT f, COLORREF color, UINT flags = DT_LEFT | DT_SINGLELINE | DT_VCENTER) {
    HGDIOBJ old = SelectObject(dc, f);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags);
    SelectObject(dc, old);
}

std::wstring fit(const std::wstring& s, size_t maxChars) {
    if (s.size() <= maxChars) return s;
    return s.substr(0, maxChars - 1) + L"\x2026";
}

std::wstring fmtDuration(int seconds) {
    if (seconds <= 0) return L"";
    wchar_t buf[32];
    int h = seconds / 3600, m = (seconds % 3600) / 60, s = seconds % 60;
    if (h > 0) {
        swprintf(buf, 32, L"%d:%02d:%02d", h, m, s);
    } else {
        swprintf(buf, 32, L"%d:%02d", m, s);
    }
    return buf;
}

std::wstring fmtViews(long long v) {
    wchar_t buf[48];
    if (v <= 0) return L"";
    if (v >= 1000000000LL) swprintf(buf, 48, L"%.1fB views", v / 1e9);
    else if (v >= 1000000LL) swprintf(buf, 48, L"%.1fM views", v / 1e6);
    else if (v >= 1000LL) swprintf(buf, 48, L"%lldK views", (long long)(v / 1000));
    else swprintf(buf, 48, L"%lld views", v);
    return buf;
}

// ---------------------------------------------------------------------------
// Thumbnails
// ---------------------------------------------------------------------------

std::mutex g_thumbMutex;
std::map<std::string, HBITMAP> g_thumbs;
std::map<std::string, bool> g_thumbWanted;

HBITMAP decodeImage(const std::string& bytes) {
    if (bytes.empty()) return nullptr;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!mem) return nullptr;
    void* p = GlobalLock(mem);
    memcpy(p, bytes.data(), bytes.size());
    GlobalUnlock(mem);
    IStream* stream = nullptr;
    if (CreateStreamOnHGlobal(mem, TRUE, &stream) != S_OK) {
        GlobalFree(mem);
        return nullptr;
    }
    HBITMAP result = nullptr;
    {
        Bitmap bmp(stream);
        if (bmp.GetLastStatus() == Ok && bmp.GetWidth() > 0) {
            Color bg(255, 11, 13, 17);
            HBITMAP made = nullptr;
            if (bmp.GetHBITMAP(bg, &made) == Ok) result = made;
        }
    }
    stream->Release();
    return result;
}

HBITMAP thumbGet(const std::string& id) {
    std::lock_guard<std::mutex> lock(g_thumbMutex);
    auto it = g_thumbs.find(id);
    return it == g_thumbs.end() ? nullptr : it->second;
}

void thumbRequest(const std::string& id, const std::string& url) {
    {
        std::lock_guard<std::mutex> lock(g_thumbMutex);
        if (g_thumbs.count(id) || g_thumbWanted.count(id)) return;
        g_thumbWanted[id] = true;
    }
    std::wstring path = dataDir() + L"\\thumbs\\" + utf8ToWide(id) + L".jpg";
    workPost([id, url, path] {
        std::string bytes;
        bool have = false;
        {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                char buf[8192];
                DWORD got = 0;
                while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got > 0) bytes.append(buf, got);
                CloseHandle(h);
                have = bytes.size() > 100;
            }
        }
        if (!have) {
            HttpResult r = httpRequest(L"GET", utf8ToWide(url), "", {}, 20000);
            if (!r.ok || r.body.size() < 100) {
                logLine("thumbnail %s failed: %s (%d bytes)", id.c_str(), r.error.c_str(), (int)r.body.size());
                std::lock_guard<std::mutex> lock(g_thumbMutex);
                g_thumbWanted.erase(id);
                return;
            }
            bytes = r.body;
            HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                WriteFile(h, bytes.data(), (DWORD)bytes.size(), &written, nullptr);
                CloseHandle(h);
            }
        }
        uiPost([id, bytes] {
            HBITMAP bmp = decodeImage(bytes);
            if (!bmp) {
                logLine("thumbnail %s could not be decoded (%d bytes)", id.c_str(), (int)bytes.size());
                return;
            }
            {
                std::lock_guard<std::mutex> lock(g_thumbMutex);
                if (g_thumbs.size() > 300) {
                    for (auto& kv : g_thumbs) DeleteObject(kv.second);
                    g_thumbs.clear();
                }
                g_thumbs[id] = bmp;
            }
            InvalidateRect(GetActiveWindow(), nullptr, FALSE);
            if (HWND w = GetActiveWindow()) InvalidateRect(w, nullptr, FALSE);
        });
    });
}

// ---------------------------------------------------------------------------
// App state
// ---------------------------------------------------------------------------

enum class View { Grid, Player, Shorts };

struct Card {
    RECT rect;
    VideoItem item;
};

struct Hit {
    RECT rect;
    std::string id;
};

struct Rects {
    RECT header{}, content{}, footer{};
    RECT search{}, searchBtn{};
    RECT tabHome{}, tabShorts{}, tabSubs{}, tabHistory{};
    RECT signBtn{}, qualityBtn{}, updateBtn{};
    RECT video{}, playPause{}, back5{}, fwd5{}, muteBtn{}, backBtn{}, stopBtn{};
    RECT sheet{}, sheetCancel{};
};

struct App {
    HWND hwnd = nullptr;
    View view = View::Grid;
    std::string tab = "home";
    std::wstring query;
    bool searchFocused = true;
    size_t caret = 0;
    std::vector<VideoItem> items;
    std::vector<Card> cards;
    int scroll = 0;
    int contentHeight = 0;
    int hoverCard = -1;
    bool loading = false;
    std::wstring status;
    std::wstring error;
    bool errorIsInfo = false;

    // playback
    std::string playingId;
    std::string playingTitle;
    bool playing = false;
    bool paused = false;
    bool muted = false;
    std::string rendererUsed;
    HWND videoChild = nullptr;
    HANDLE mpvProc = nullptr;
    MpvIpc* ipc = nullptr;
    int comboIndex = 0;
    int comboAttempt = 0;
    std::string pendingVideoId;  // what we asked mpv to play

    // shorts
    std::vector<VideoItem> shorts;
    int shortIndex = 0;
    std::map<std::string, std::vector<std::string>> urlCache;

    // sign-in
    bool signedIn = false;
    std::string account;
    bool sheetOpen = false;
    std::wstring sheetCode;
    std::wstring sheetUrl;
    std::wstring sheetStatus;
    bool sheetPolling = false;
    bool sheetError = false;

    bool caretOn = true;
} A;

Rects g_rects;

// ---------------------------------------------------------------------------
// mpv control
// ---------------------------------------------------------------------------

std::wstring mpvPipeName() {
    wchar_t buf[128];
    swprintf(buf, 128, L"\\\\.\\pipe\\smartertube-mpv-%lu", (unsigned long)GetCurrentProcessId());
    return buf;
}

void killMpv() {
    if (A.ipc) A.ipc->close();
    if (A.mpvProc) {
        TerminateProcess(A.mpvProc, 0);
        CloseHandle(A.mpvProc);
        A.mpvProc = nullptr;
    }
    A.playing = false;
    A.paused = false;
    A.pendingVideoId.clear();
}

struct Combo {
    const wchar_t* name;
    const wchar_t* args;
};

// Tried in order until one stays alive. The first is the classic combination
// for DirectX 10-era cards, which cannot use the d3d11 path Chromium needs.
const Combo kCombos[] = {
    // vo=direct3d is the one proven to render on a GeForce 210; dxva2-copy is
    // tried first because the direct (zero-copy) device could not be created
    // there. Then plain dxva2, then the gpu path, then software.
    {L"direct3d + dxva2-copy", L"--vo=direct3d --hwdec=dxva2-copy"},
    {L"direct3d + dxva2", L"--vo=direct3d --hwdec=dxva2"},
    {L"gpu(opengl) + dxva2-copy", L"--vo=gpu --gpu-api=opengl --hwdec=dxva2-copy"},
    {L"direct3d, software decode", L"--vo=direct3d --hwdec=no"},
};

bool startMpv(int comboIndex) {
    killMpv();
    std::string mpv = mpvPath();
    if (mpv.empty() || !A.videoChild) return false;
    if (comboIndex < 0 || comboIndex >= 4) comboIndex = 0;
    A.comboIndex = comboIndex;

    wchar_t wid[32];
    swprintf(wid, 32, L"--wid=%llu", (unsigned long long)(uintptr_t)A.videoChild);

    std::wstring cmd = L"\"" + utf8ToWide(mpv) + L"\" --no-config --idle=yes --force-window=no --osc=no --ytdl=no "
                       L"--input-default-bindings=no --input-ipc-server=\"" + mpvPipeName() + L"\" " + wid +
                       L" --cache=yes --cache-secs=30 --volume=" + utf8ToWide(std::to_string(g_settings.volume)) +
                       L" --log-file=\"" + (dataDir() + L"\\logs\\mpv.log") + L"\" --title=SmarterTube ";
    cmd += kCombos[comboIndex].args;

    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    std::wstring mut = cmd;
    if (!CreateProcessW(nullptr, &mut[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        logLine("mpv start failed (%lu) combo %d", GetLastError(), comboIndex);
        return false;
    }
    CloseHandle(pi.hThread);
    A.mpvProc = pi.hProcess;
    logLine("mpv started, combo %d (%s)", comboIndex, wideToUtf8(kCombos[comboIndex].name).c_str());

    A.ipc = new MpvIpc();
    if (!A.ipc->connect(mpvPipeName(), 8000)) {
        logLine("mpv pipe did not appear");
        killMpv();
        return false;
    }
    A.rendererUsed = wideToUtf8(kCombos[comboIndex].name);
    return true;
}

bool mpvAlive() {
    if (!A.mpvProc) return false;
    DWORD code = 0;
    if (!GetExitCodeProcess(A.mpvProc, &code)) return false;
    return code == STILL_ACTIVE;
}

// Loads a stream into mpv, starting it (and falling back through the renderer
// combinations) when needed.
void playResolved(const VideoItem& item, const std::vector<std::string>& urls, bool loop) {
    if (urls.empty()) {
        A.error = L"No stream to play.";
        return;
    }
    if (!A.ipc) A.ipc = new MpvIpc();
    if (!A.ipc->alive() || !mpvAlive()) {
        bool ok = false;
        for (int i = A.comboAttempt; i < 4 && !ok; ++i) {
            ok = startMpv(i);
            if (ok) {
                Sleep(150);
                if (!mpvAlive()) {
                    logLine("mpv exited at once with combo %d", i);
                    killMpv();
                    ok = false;
                }
            }
        }
        if (!ok) {
            A.error = L"The player would not start. The log has the details.";
            A.playing = false;
            return;
        }
    }

    std::string err;
    if (!A.ipc->cmd({"set", "loop-file", loop ? "inf" : "no"}, &err)) {
        A.error = utf8ToWide("Could not talk to the player: " + err);
        A.playing = false;
        InvalidateRect(A.hwnd, nullptr, FALSE);
        return;
    }
    A.ipc->cmd({"set", "mute", A.muted ? "yes" : "no"}, &err);
    if (urls.size() > 1) {
        if (!A.ipc->cmd({"set", "audio-file", urls[1]}, &err)) {
            logLine("audio track not accepted: %s", err.c_str());
        }
    }
    if (!A.ipc->cmd({"loadfile", urls[0], "replace"}, &err)) {
        A.error = utf8ToWide("The player refused the video: " + err);
        logLine("loadfile failed for %s: %s", item.id.c_str(), err.c_str());
        A.playing = false;
        InvalidateRect(A.hwnd, nullptr, FALSE);
        return;
    }
    A.ipc->cmd({"set", "pause", "no"}, &err);

    A.playingId = item.id;
    A.playingTitle = item.title;
    A.playing = true;
    A.paused = false;
    A.pendingVideoId.clear();
    A.error.clear();

    // A loaded file is not a picture on screen. Ask the player whether its
    // video output is actually configured, and report honestly when it is not.
    workPost([] {
        std::string derr, data, fmt;
        bool onScreen = false;
        for (int i = 0; i < 40; ++i) {
            if (!A.ipc) break;
            if (A.ipc->cmd({"get_property", "vo-configured"}, &derr, &data, 2000) && data == "yes") {
                onScreen = true;
                A.ipc->cmd({"get_property", "video-format"}, &derr, &fmt, 2000);
                break;
            }
            Sleep(150);
        }
        uiPost([onScreen, fmt] {
            if (onScreen) {
                logLine("video output configured, format %s", fmt.c_str());
                A.status.clear();
                A.error.clear();
                InvalidateRect(A.hwnd, nullptr, FALSE);
                return;
            }
            logLine("no picture with combo %d", A.comboAttempt);
            if (A.comboAttempt + 1 < 4) {
                A.comboAttempt++;
                std::string id = A.playingId;
                std::string title = A.playingTitle;
                bool loop = (A.view == View::Shorts);
                killMpv();
                auto it = A.urlCache.find(id);
                if (!id.empty() && it != A.urlCache.end() && !it->second.empty()) {
                    VideoItem again;
                    again.id = id;
                    again.title = title;
                    A.playing = false;
                    playResolved(again, it->second, loop);
                    return;
                }
            }
            A.error = L"The video loaded but the player could not put a picture on screen. "
                      L"Try another quality, or press Update yt-dlp. The log has the player's reason.";
            InvalidateRect(A.hwnd, nullptr, FALSE);
        });
    });

    InvalidateRect(A.hwnd, nullptr, FALSE);
}

void startPlayback(const VideoItem& item, bool loop) {
    A.error.clear();
    A.status = L"Getting the stream...";
    A.pendingVideoId = item.id;
    std::string quality = g_settings.quality;
    workPost([item, loop, quality] {
        std::vector<std::string> urls;
        std::string err;
        bool ok = resolveStream(item.id, quality, urls, err);
        uiPost([item, loop, urls, ok, err] {
            A.status.clear();
            if (!ok) {
                A.error = utf8ToWide("Could not get a stream: " + err);
                A.errorIsInfo = false;
                A.pendingVideoId.clear();
                InvalidateRect(A.hwnd, nullptr, FALSE);
                return;
            }
            A.urlCache[item.id] = urls;
            playResolved(item, urls, loop);
            InvalidateRect(A.hwnd, nullptr, FALSE);
        });
    });
}

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------

Rects computeLayout(int w, int h) {
    Rects r;
    r.header = {0, 0, w, S(58)};
    r.footer = {0, h - S(42), w, h};
    r.content = {0, r.header.bottom, w, r.footer.top};

    int pad = S(18);
    int cy = S(29);
    const int brandW = S(186);
    const int btnH = S(36);

    // Right-hand controls are anchored to the right edge.
    int right = w - pad;
    r.updateBtn = {right - S(104), cy - btnH / 2, right, cy + btnH / 2};
    right = r.updateBtn.left - S(8);
    r.qualityBtn = {right - S(84), cy - btnH / 2, right, cy + btnH / 2};
    right = r.qualityBtn.left - S(8);
    r.signBtn = {right - S(90), cy - btnH / 2, right, cy + btnH / 2};

    // Tabs sit between the search box and those controls.
    int tabW[4] = {S(62), S(70), S(64), S(74)};  // Home, Shorts, Subs, History
    int tabsTotal = tabW[0] + tabW[1] + tabW[2] + tabW[3] + S(18);
    int tabsLeft = r.signBtn.left - S(16) - tabsTotal;
    int x = pad + brandW;
    int searchRight = tabsLeft - S(12);
    int searchW = searchRight - x;
    if (searchW < S(150)) searchW = S(150);
    r.search = {x, cy - btnH / 2, x + searchW, cy + btnH / 2};
    r.searchBtn = {r.search.right + S(8), cy - btnH / 2, r.search.right + S(8) + S(80), cy + btnH / 2};

    int tx = tabsLeft;
    r.tabHome = {tx, cy - S(16), tx + tabW[0], cy + S(16)};
    tx = r.tabHome.right + S(6);
    r.tabShorts = {tx, cy - S(16), tx + tabW[1], cy + S(16)};
    tx = r.tabShorts.right + S(6);
    r.tabSubs = {tx, cy - S(16), tx + tabW[2], cy + S(16)};
    tx = r.tabSubs.right + S(6);
    r.tabHistory = {tx, cy - S(16), tx + tabW[3], cy + S(16)};

    if (A.view == View::Player) {
        RECT c = r.content;
        int pad = S(16);
        r.backBtn = {c.left + pad, c.top + S(10), c.left + pad + S(78), c.top + S(42)};
        r.video = {c.left + pad, c.top + S(52), c.right - pad, c.bottom - S(58)};
        int by = c.bottom - S(46);
        int bx = c.left + pad;
        r.playPause = {bx, by, bx + S(86), by + S(34)};
        bx = r.playPause.right + S(8);
        r.back5 = {bx, by, bx + S(64), by + S(34)};
        bx = r.back5.right + S(8);
        r.fwd5 = {bx, by, bx + S(64), by + S(34)};
        bx = r.fwd5.right + S(8);
        r.muteBtn = {bx, by, bx + S(74), by + S(34)};
        r.stopBtn = {c.right - pad - S(78), by, c.right - pad, by + S(34)};
    } else if (A.view == View::Shorts) {
        RECT c = r.content;
        int pad = S(16);
        r.backBtn = {c.left + pad, c.top + S(10), c.left + pad + S(78), c.top + S(42)};
        int videoH = c.bottom - c.top - S(120);
        int videoW = videoH * 9 / 16;
        int cx = (c.left + c.right) / 2;
        r.video = {cx - videoW / 2, c.top + S(56), cx + videoW / 2, c.top + S(56) + videoH};
        int by = r.video.bottom + S(12);
        int bx = cx - S(190);
        r.playPause = {bx, by, bx + S(86), by + S(34)};
        bx = r.playPause.right + S(8);
        r.muteBtn = {bx, by, bx + S(74), by + S(34)};
        bx = r.muteBtn.right + S(8);
        r.fwd5 = {bx, by, bx + S(96), by + S(34)};
        r.stopBtn = {r.fwd5.right + S(8), by, r.fwd5.right + S(8) + S(78), by + S(34)};
    }

    int sw = S(520), sh = S(300);
    int sx = (w - sw) / 2, sy = (h - sh) / 2;
    r.sheet = {sx, sy, sx + sw, sy + sh};
    r.sheetCancel = {r.sheet.right - S(100), r.sheet.bottom - S(50), r.sheet.right - S(20), r.sheet.bottom - S(16)};
    return r;
}

void layoutCards(int w) {
    A.cards.clear();
    int pad = S(18);
    int cardW = S(248);
    int thumbH = cardW * 9 / 16;
    int cardH = thumbH + S(66);
    int gap = S(16);
    int avail = w - pad * 2;
    int cols = std::max(1, (avail + gap) / (cardW + gap));
    int totalW = cols * cardW + (cols - 1) * gap;
    int startX = pad + (avail - totalW) / 2;
    int y0 = g_rects.content.top + S(14) - A.scroll;
    for (size_t i = 0; i < A.items.size(); ++i) {
        int row = (int)i / cols, col = (int)i % cols;
        RECT r{startX + col * (cardW + gap), y0 + row * (cardH + gap), 0, 0};
        r.right = r.left + cardW;
        r.bottom = r.top + cardH;
        A.cards.push_back({r, A.items[i]});
    }
    int rows = (int)((A.items.size() + cols - 1) / cols);
    A.contentHeight = rows * (cardH + gap) + S(20);
}

// ---------------------------------------------------------------------------
// Painting
// ---------------------------------------------------------------------------

void paintGrid(HDC dc, const RECT& c) {
    int w = c.right - c.left;
    layoutCards(w);
    for (const auto& card : A.cards) {
        if (card.rect.bottom < c.top || card.rect.top > c.bottom) continue;
        bool hover = false;
        POINT p;
        if (GetCursorPos(&p)) {
            ScreenToClient(A.hwnd, &p);
            hover = PtInRect(&card.rect, p) != 0;
        }
        roundRect(dc, card.rect, S(12), hover ? RGB(26, 30, 38) : T.panel, hover ? RGB(56, 64, 79) : T.line);
        int thumbH = card.rect.right - card.rect.left;
        thumbH = thumbH * 9 / 16;
        RECT tr{card.rect.left + 1, card.rect.top + 1, card.rect.right - 1, card.rect.top + thumbH};
        fillRect(dc, tr, RGB(11, 13, 17));
        HBITMAP bmp = thumbGet(card.item.id);
        if (bmp) {
            HDC mem = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(mem, bmp);
            SetStretchBltMode(dc, HALFTONE);
            StretchBlt(dc, tr.left, tr.top, tr.right - tr.left, tr.bottom - tr.top, mem, 0, 0, 320, 180, SRCCOPY);
            SelectObject(mem, old);
            DeleteDC(mem);
        } else {
            thumbRequest(card.item.id, card.item.thumb);
        }
        std::wstring dur = card.item.live ? L"LIVE" : fmtDuration(card.item.duration);
        if (!dur.empty()) {
            RECT br{tr.right - S(52), tr.bottom - S(22), tr.right - S(6), tr.bottom - S(4)};
            roundRect(dc, br, S(4), card.item.live ? T.accent : RGB(0, 0, 0), card.item.live ? T.accent : RGB(0, 0, 0));
            textOut(dc, dur, br, F.small, RGB(255, 255, 255), DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        }
        RECT t1{card.rect.left + S(12), card.rect.top + thumbH + S(8), card.rect.right - S(12),
                card.rect.top + thumbH + S(46)};
        textOut(dc, fit(utf8ToWide(card.item.title), 64), t1, F.card, T.text, DT_LEFT | DT_WORDBREAK | DT_END_ELLIPSIS);
        RECT t2{card.rect.left + S(12), card.rect.top + thumbH + S(46), card.rect.right - S(12),
                card.rect.top + thumbH + S(62)};
        textOut(dc, fit(utf8ToWide(card.item.channel), 40), t2, F.small, T.muted);
    }
    if (A.items.empty() && !A.loading) {
        RECT e = c;
        textOut(dc, L"Search for something, or open a tab above.", e, F.body, T.muted, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    }
}

void paintButton(HDC dc, const RECT& r, const std::wstring& label, bool primary, bool active) {
    COLORREF fill = primary ? T.accent : (active ? T.panel2 : T.panel);
    COLORREF border = primary ? T.accent : (active ? RGB(58, 65, 82) : T.line);
    roundRect(dc, r, S(8), fill, border);
    textOut(dc, label, r, F.btn, primary ? RGB(255, 255, 255) : (active ? T.text : T.muted),
            DT_CENTER | DT_SINGLELINE | DT_VCENTER);
}

void paintHeader(HDC dc, const Rects& r) {
    fillRect(dc, r.header, T.bg);
    fillRect(dc, RECT{0, r.header.bottom - 1, r.header.right, r.header.bottom}, T.line);

    RECT dot{S(18), S(22), S(32), S(36)};
    roundRect(dc, dot, S(4), T.accent, T.accent);
    RECT brand{S(40), S(14), S(196), S(44)};
    textOut(dc, L"SmarterTube", brand, F.h1, T.text);

    roundRect(dc, r.search, S(9), T.panel, A.searchFocused ? RGB(58, 65, 82) : T.line);
    RECT inner = r.search;
    inner.left += S(12);
    inner.right -= S(8);
    std::wstring shown = A.query;
    if (shown.empty() && !A.searchFocused) shown = L"Search YouTube";
    textOut(dc, shown, inner, F.body, A.query.empty() ? T.muted : T.text);
    if (A.searchFocused && A.caretOn) {
        // Caret after the text.
        HGDIOBJ old = SelectObject(dc, F.body);
        SIZE sz{};
        std::wstring before = A.query.substr(0, A.caret);
        GetTextExtentPoint32W(dc, before.c_str(), (int)before.size(), &sz);
        SelectObject(dc, old);
        int cx = inner.left + sz.cx + 1;
        fillRect(dc, RECT{cx, r.search.top + S(9), cx + 1, r.search.bottom - S(9)}, T.text);
    }
    paintButton(dc, r.searchBtn, L"Search", true, false);

    struct TabDef { RECT rect; const wchar_t* label; const char* id; } tabs[] = {
        {r.tabHome, L"Home", "home"},
        {r.tabShorts, L"Shorts", "shorts"},
        {r.tabSubs, L"Subs", "subs"},
        {r.tabHistory, L"History", "history"},
    };
    for (const auto& t : tabs) {
        bool on = (A.tab == t.id);
        paintButton(dc, t.rect, t.label, false, on);
        if (on) {
            RECT bar{t.rect.left + S(10), t.rect.bottom - S(4), t.rect.right - S(10), t.rect.bottom - S(1)};
            fillRect(dc, bar, T.accent);
        }
    }

    paintButton(dc, r.signBtn, A.signedIn ? L"Sign out" : L"Sign in", false, false);
    paintButton(dc, r.qualityBtn, L"", false, false);
    {
        RECT t = r.qualityBtn;
        t.right -= S(20);
        textOut(dc, utf8ToWide(g_settings.quality) + L"p", t, F.btn, T.muted,
                DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        POINT tri[3] = {{r.qualityBtn.right - S(16), r.qualityBtn.top + S(14)},
                        {r.qualityBtn.right - S(6), r.qualityBtn.top + S(14)},
                        {r.qualityBtn.right - S(11), r.qualityBtn.top + S(21)}};
        HBRUSH b = CreateSolidBrush(T.muted);
        HGDIOBJ oldB = SelectObject(dc, b);
        HGDIOBJ oldP = SelectObject(dc, GetStockObject(NULL_PEN));
        Polygon(dc, tri, 3);
        SelectObject(dc, oldB);
        SelectObject(dc, oldP);
        DeleteObject(b);
    }
    paintButton(dc, r.updateBtn, L"Update yt-dlp", false, false);
}

void paintFooter(HDC dc, const Rects& r) {
    fillRect(dc, r.footer, T.panel);
    fillRect(dc, RECT{0, r.footer.top, r.footer.right, r.footer.top + 1}, T.line);
    RECT dot{S(18), r.footer.top + S(18), S(27), r.footer.top + S(27)};
    roundRect(dc, dot, S(4), A.playing ? T.ok : RGB(68, 68, 68), A.playing ? T.ok : RGB(68, 68, 68));
    RECT label{S(36), r.footer.top, r.footer.right - S(24), r.footer.bottom};
    std::wstring txt = A.playing ? utf8ToWide(A.playingTitle) : L"Nothing playing";
    if (A.playing) {
        txt += L"   ";
        txt += utf8ToWide(A.rendererUsed);
        if (A.paused) txt += L"  (paused)";
        if (A.muted) txt += L"  (muted)";
    }
    textOut(dc, fit(txt, 150), label, F.small, A.playing ? T.text : T.muted);
}

void paintPlayer(HDC dc, const Rects& r) {
    paintButton(dc, r.backBtn, L"Back", false, false);
    RECT title{r.backBtn.right + S(16), r.content.top + S(10), r.content.right - S(16), r.content.top + S(42)};
    textOut(dc, fit(utf8ToWide(A.playingTitle), 110), title, F.body, T.text);
    paintButton(dc, r.playPause, A.paused ? L"Play" : L"Pause", true, false);
    paintButton(dc, r.back5, L"-5s", false, false);
    paintButton(dc, r.fwd5, L"+5s", false, false);
    paintButton(dc, r.muteBtn, A.muted ? L"Unmute" : L"Mute", false, A.muted);
    paintButton(dc, r.stopBtn, L"Stop", false, false);
}

void paintShorts(HDC dc, const Rects& r) {
    paintButton(dc, r.backBtn, L"Back", false, false);
    fillRect(dc, r.video, RGB(0, 0, 0));
    if (A.shorts.empty()) {
        textOut(dc, L"No shorts loaded.", r.video, F.body, T.muted, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
        return;
    }
    const VideoItem& it = A.shorts[A.shortIndex];
    RECT t{r.video.left, r.video.top - S(42), r.video.right, r.video.top - S(10)};
    textOut(dc, fit(utf8ToWide(it.title), 80), t, F.card, T.text, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    paintButton(dc, r.playPause, A.paused ? L"Play" : L"Pause", true, false);
    paintButton(dc, r.muteBtn, A.muted ? L"Unmute" : L"Mute", false, A.muted);
    paintButton(dc, r.fwd5, L"Next", false, false);
    paintButton(dc, r.stopBtn, L"Stop", false, false);
    wchar_t buf[64];
    swprintf(buf, 64, L"%d / %d", A.shortIndex + 1, (int)A.shorts.size());
    RECT counter{r.video.right + S(12), r.video.top, r.video.right + S(120), r.video.top + S(24)};
    textOut(dc, buf, counter, F.small, T.muted);
    RECT hint{r.content.left, r.stopBtn.bottom + S(6), r.content.right, r.stopBtn.bottom + S(26)};
    textOut(dc, L"Scroll or use the arrow keys for the next short", hint, F.small, T.muted,
            DT_CENTER | DT_SINGLELINE | DT_VCENTER);
}

void paintSheet(HDC dc, const Rects& r) {
    RECT full{0, 0, r.sheet.right + S(2000), r.sheet.bottom + S(2000)};
    (void)full;
    roundRect(dc, r.sheet, S(16), T.panel, T.line);
    RECT h{r.sheet.left + S(24), r.sheet.top + S(20), r.sheet.right - S(24), r.sheet.top + S(52)};
    textOut(dc, L"Sign in to YouTube", h, F.h1, T.text);
    RECT p{r.sheet.left + S(24), r.sheet.top + S(56), r.sheet.right - S(24), r.sheet.top + S(100)};
    textOut(dc, L"No password is typed here. Enter this code on Google's page, on this PC or your phone.", p, F.small,
            T.muted, DT_LEFT | DT_WORDBREAK);
    RECT codeBox{r.sheet.left + S(24), r.sheet.top + S(108), r.sheet.right - S(24), r.sheet.top + S(176)};
    roundRect(dc, codeBox, S(10), RGB(11, 13, 17), RGB(58, 65, 82));
    textOut(dc, A.sheetCode, codeBox, F.code, T.text, DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    RECT u{r.sheet.left + S(24), r.sheet.top + S(186), r.sheet.right - S(24), r.sheet.top + S(210)};
    textOut(dc, A.sheetUrl, u, F.body, RGB(124, 196, 255), DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    RECT st{r.sheet.left + S(24), r.sheet.top + S(216), r.sheet.right - S(24), r.sheet.top + S(244)};
    textOut(dc, A.sheetStatus, st, F.small, A.sheetError ? RGB(255, 157, 157) : T.muted,
            DT_CENTER | DT_SINGLELINE | DT_VCENTER);
    paintButton(dc, r.sheetCancel, L"Cancel", false, false);
}

void paintAll(HDC dc, int w, int h) {
    fillRect(dc, RECT{0, 0, w, h}, T.bg);
    paintHeader(dc, g_rects);

    if (!A.error.empty()) {
        RECT b{S(18), g_rects.content.top + S(8), w - S(18), g_rects.content.top + S(56)};
        roundRect(dc, b, S(10), RGB(36, 20, 22), RGB(90, 42, 42));
        RECT t = b;
        t.left += S(12);
        t.right -= S(12);
        textOut(dc, fit(A.error, 160), t, F.small, RGB(255, 215, 215), DT_LEFT | DT_WORDBREAK);
    }

    switch (A.view) {
    case View::Grid: paintGrid(dc, g_rects.content); break;
    case View::Player: paintPlayer(dc, g_rects); break;
    case View::Shorts: paintShorts(dc, g_rects); break;
    }
    paintFooter(dc, g_rects);
    if (A.sheetOpen) paintSheet(dc, g_rects);
}

// ---------------------------------------------------------------------------
// Actions
// ---------------------------------------------------------------------------

void loadTab(const std::string& tab);
void openShorts();
void placeVideoChild();

void doSearch() {
    std::string q = wideToUtf8(A.query);
    A.tab = "search";
    if (q.empty()) return;
    A.tab = "search";
    A.view = View::Grid;
    A.loading = true;
    A.error.clear();
    A.status = L"Searching...";
    A.scroll = 0;
    A.items.clear();
    workPost([q] {
        std::vector<VideoItem> items;
        std::string err;
        bool ok = searchVideos(q, 18, items, err);
        uiPost([items, ok, err] {
            A.loading = false;
            A.status.clear();
            if (ok) {
                A.items = items;
            } else {
                A.items.clear();
                A.error = utf8ToWide("Search failed: " + err);
            }
            InvalidateRect(A.hwnd, nullptr, FALSE);
        });
    });
}

void loadTab(const std::string& tab) {
    A.tab = tab;
    A.view = View::Grid;
    A.scroll = 0;
    A.error.clear();
    if (tab == "shorts") {
        openShorts();
        return;
    }
    if (tab == "search") return;
    if (!A.signedIn) {
        A.items.clear();
        A.error = L"Sign in to see your " + utf8ToWide(tab == "subs" ? "subscriptions" : (tab == "home" ? "home feed" : "history")) + L".";
        A.errorIsInfo = true;
        InvalidateRect(A.hwnd, nullptr, FALSE);
        return;
    }
    std::string browseId = (tab == "home") ? "FEwhat_to_watch" : (tab == "subs" ? "FEsubscriptions" : "FEhistory");
    A.loading = true;
    A.status = L"Loading...";
    A.items.clear();
    InvalidateRect(A.hwnd, nullptr, FALSE);
    workPost([browseId] {
        std::vector<VideoItem> items;
        std::string err;
        bool ok = feedBrowse(browseId, items, err);
        uiPost([items, ok, err] {
            A.loading = false;
            A.status.clear();
            if (ok) {
                A.items = items;
            } else {
                A.items.clear();
                A.error = utf8ToWide("Could not load that feed: " + err);
            }
            InvalidateRect(A.hwnd, nullptr, FALSE);
        });
    });
}

void showVideo(int index, bool shorts) {
    const std::vector<VideoItem>& list = shorts ? A.shorts : A.items;
    if (index < 0 || index >= (int)list.size()) return;
    const VideoItem& item = list[index];
    A.view = shorts ? View::Shorts : View::Player;
    if (shorts) A.shortIndex = index;
    A.comboAttempt = 0;
    placeVideoChild();
    UpdateWindow(A.hwnd);
    InvalidateRect(A.hwnd, nullptr, FALSE);

    auto it = A.urlCache.find(item.id);
    if (it != A.urlCache.end() && !it->second.empty()) {
        playResolved(item, it->second, shorts);
        InvalidateRect(A.hwnd, nullptr, FALSE);
        // Preload the next one.
        if (shorts && index + 1 < (int)A.shorts.size()) {
            VideoItem next = A.shorts[index + 1];
            if (!A.urlCache.count(next.id)) {
                std::string q = g_settings.quality;
                workPost([next, q] {
                    std::vector<std::string> urls;
                    std::string err;
                    if (resolveStream(next.id, q, urls, err)) {
                        uiPost([id = next.id, urls] { A.urlCache[id] = urls; });
                    }
                });
            }
        }
        return;
    }
    startPlayback(item, shorts);
}

void openShorts() {
    A.tab = "shorts";
    A.view = View::Shorts;
    A.error.clear();
    if (!A.shorts.empty()) {
        showVideo(A.shortIndex, true);
        return;
    }
    A.loading = true;
    A.status = L"Loading shorts...";
    InvalidateRect(A.hwnd, nullptr, FALSE);
    workPost([] {
        std::vector<VideoItem> items;
        std::string err;
        bool ok = searchVideos("shorts", 20, items, err);
        uiPost([items, ok, err] {
            A.loading = false;
            A.status.clear();
            if (!ok) {
                A.error = utf8ToWide("Could not load shorts: " + err);
                InvalidateRect(A.hwnd, nullptr, FALSE);
                return;
            }
            A.shorts = items;
            A.shortIndex = 0;
            InvalidateRect(A.hwnd, nullptr, FALSE);
            showVideo(0, true);
        });
    });
}

void openSignIn() {
    logLine("opening sign-in sheet");
    A.sheetOpen = true;
    if (A.videoChild) ShowWindow(A.videoChild, SW_HIDE);
    A.sheetError = false;
    A.sheetCode = L"...";
    A.sheetStatus = L"Asking Google for a code...";
    A.sheetUrl = L"https://www.google.com/device";
    InvalidateRect(A.hwnd, nullptr, FALSE);
    workPost([] {
        DeviceFlow flow;
        std::string err;
        bool ok = startDeviceFlow(flow, err);
        uiPost([ok, flow, err] {
            if (!ok) {
                A.sheetError = true;
                A.sheetStatus = utf8ToWide(err);
                A.sheetPolling = false;
            } else {
                A.sheetCode = utf8ToWide(flow.userCode);
                A.sheetUrl = utf8ToWide(flow.verificationUrl);
                A.sheetStatus = L"Waiting for you to approve...";
                A.sheetPolling = true;
            }
            InvalidateRect(A.hwnd, nullptr, FALSE);
        });
    });
}

void pollSignIn() {
    if (!A.sheetPolling) return;
    A.sheetPolling = false;  // one poll in flight at a time
    workPost([] {
        std::string account;
        std::string err;
        PollStatus st = pollDeviceFlow(account, err);
        uiPost([st, account, err] {
            if (st == PollStatus::Pending) {
                A.sheetPolling = true;
                return;
            }
            if (st == PollStatus::Done) {
                A.signedIn = true;
                A.account = account;
                A.sheetStatus = utf8ToWide(account.empty() ? "Signed in." : "Signed in as " + account);
                Sleep(0);
                A.sheetOpen = false;
                loadTab("home");
            } else {
                A.sheetError = true;
                A.sheetStatus = utf8ToWide(err.empty() ? "Sign-in failed" : err);
            }
            InvalidateRect(A.hwnd, nullptr, FALSE);
        });
    });
}

void togglePlayPause() {
    if (!A.ipc || !A.playing) return;
    A.paused = !A.paused;
    A.ipc->cmd({"set", "pause", A.paused ? "yes" : "no"});
    InvalidateRect(A.hwnd, nullptr, FALSE);
}

void toggleMute() {
    A.muted = !A.muted;
    if (A.ipc) A.ipc->cmd({"set", "mute", A.muted ? "yes" : "no"});
    InvalidateRect(A.hwnd, nullptr, FALSE);
}

void seekBy(int seconds) {
    if (!A.ipc || !A.playing) return;
    A.ipc->cmd({"seek", std::to_string(seconds), "relative"});
}

void stopPlayback() {
    killMpv();
    A.view = View::Grid;
    A.playing = false;
    InvalidateRect(A.hwnd, nullptr, FALSE);
}

void changeQuality() {
    HMENU m = CreatePopupMenu();
    const wchar_t* opts[] = {L"1080p", L"720p", L"480p", L"360p"};
    const char* vals[] = {"1080", "720", "480", "360"};
    for (int i = 0; i < 4; ++i) {
        UINT flags = MF_STRING | (g_settings.quality == vals[i] ? MF_CHECKED : 0);
        AppendMenuW(m, flags, 1000 + i, opts[i]);
    }
    POINT p{g_rects.qualityBtn.left, g_rects.qualityBtn.bottom};
    ClientToScreen(A.hwnd, &p);
    int sel = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, 0, A.hwnd, nullptr);
    DestroyMenu(m);
    if (sel >= 1000) {
        g_settings.quality = vals[sel - 1000];
        saveSettings();
        A.urlCache.clear();
        InvalidateRect(A.hwnd, nullptr, FALSE);
    }
}

void doUpdateYtdlp() {
    A.status = L"Updating yt-dlp...";
    A.error.clear();
    InvalidateRect(A.hwnd, nullptr, FALSE);
    workPost([] {
        std::string out = updateYtdlp();
        uiPost([out] {
            A.status.clear();
            A.error = utf8ToWide("yt-dlp update: " + out);
            A.errorIsInfo = true;
            InvalidateRect(A.hwnd, nullptr, FALSE);
        });
    });
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------

bool hit(const RECT& r, POINT p) { return PtInRect(&r, p) != 0; }

void onClick(POINT p) {
    if (A.sheetOpen) {
        if (hit(g_rects.sheetCancel, p)) {
            A.sheetOpen = false;
            A.sheetPolling = false;
            cancelDeviceFlow();
            placeVideoChild();
            InvalidateRect(A.hwnd, nullptr, FALSE);
        }
        return;
    }
    if (hit(g_rects.searchBtn, p)) {
        doSearch();
        return;
    }
    if (hit(g_rects.search, p)) {
        A.searchFocused = true;
        InvalidateRect(A.hwnd, nullptr, FALSE);
        return;
    }
    A.searchFocused = false;
    if (hit(g_rects.tabHome, p)) return loadTab("home");
    if (hit(g_rects.tabShorts, p)) return loadTab("shorts");
    if (hit(g_rects.tabSubs, p)) return loadTab("subs");
    if (hit(g_rects.tabHistory, p)) return loadTab("history");
    if (hit(g_rects.qualityBtn, p)) return changeQuality();
    if (hit(g_rects.updateBtn, p)) return doUpdateYtdlp();
    if (hit(g_rects.signBtn, p)) {
        if (A.signedIn) {
            signOut();
            A.signedIn = false;
            A.account.clear();
            A.items.clear();
            A.view = View::Grid;
            A.tab = "home";
            A.error = L"Signed out. The saved sign-in was deleted.";
            A.errorIsInfo = true;
        } else {
            openSignIn();
        }
        InvalidateRect(A.hwnd, nullptr, FALSE);
        return;
    }
    if (A.view == View::Player || A.view == View::Shorts) {
        if (hit(g_rects.backBtn, p)) return stopPlayback();
        if (hit(g_rects.playPause, p)) return togglePlayPause();
        if (hit(g_rects.muteBtn, p)) return toggleMute();
        if (hit(g_rects.stopBtn, p)) return stopPlayback();
        if (hit(g_rects.back5, p)) return seekBy(-5);
        if (hit(g_rects.fwd5, p)) {
            if (A.view == View::Shorts) return showVideo(A.shortIndex + 1, true);
            return seekBy(5);
        }
        return;
    }
    for (const auto& card : A.cards) {
        if (hit(card.rect, p)) {
            for (size_t i = 0; i < A.items.size(); ++i) {
                if (A.items[i].id == card.item.id) {
                    showVideo((int)i, false);
                    return;
                }
            }
        }
    }
}

void onWheel(int delta) {
    if (A.sheetOpen) return;
    if (A.view == View::Shorts) {
        if (delta < 0) showVideo(A.shortIndex + 1, true);
        else showVideo(A.shortIndex - 1, true);
        return;
    }
    if (A.view != View::Grid) return;
    A.scroll -= (delta / 120) * S(90);
    int maxScroll = std::max(0, A.contentHeight - (int)(g_rects.content.bottom - g_rects.content.top));
    if (A.scroll > maxScroll) A.scroll = maxScroll;
    if (A.scroll < 0) A.scroll = 0;
    InvalidateRect(A.hwnd, nullptr, FALSE);
}

void onKey(WPARAM key) {
    if (A.sheetOpen) {
        if (key == VK_ESCAPE) {
            A.sheetOpen = false;
            A.sheetPolling = false;
            cancelDeviceFlow();
            InvalidateRect(A.hwnd, nullptr, FALSE);
        }
        return;
    }
    if (A.searchFocused) {
        if (key == VK_RETURN) {
            doSearch();
            return;
        }
        if (key == VK_BACK) {
            if (A.caret > 0 && !A.query.empty()) {
                A.query.erase(A.caret - 1, 1);
                --A.caret;
                InvalidateRect(A.hwnd, nullptr, FALSE);
            }
            return;
        }
    }
    switch (key) {
    case VK_ESCAPE:
        if (A.view != View::Grid) stopPlayback();
        break;
    case VK_SPACE:
        if (A.playing) togglePlayPause();
        break;
    case VK_LEFT:
        if (A.view == View::Shorts) showVideo(A.shortIndex - 1, true);
        else seekBy(-5);
        break;
    case VK_RIGHT:
    case VK_DOWN:
        if (A.view == View::Shorts) showVideo(A.shortIndex + 1, true);
        else seekBy(5);
        break;
    case VK_UP:
        if (A.view == View::Shorts) showVideo(A.shortIndex - 1, true);
        break;
    case 'M':
        toggleMute();
        break;
    case VK_F5:
        doUpdateYtdlp();
        break;
    }
}

void onChar(wchar_t ch) {
    if (!A.searchFocused || A.sheetOpen) return;
    if (ch == 8 || ch == 13 || ch == 27) return;
    if (ch < 32) return;
    if (A.caret > A.query.size()) A.caret = A.query.size();
    A.query.insert(A.query.begin() + (long)A.caret, ch);
    ++A.caret;
    InvalidateRect(A.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Window procedure
// ---------------------------------------------------------------------------

void ensureVideoChild(HWND parent) {
    if (A.videoChild) return;
    static const wchar_t* kClass = L"SmarterTubeVideoHost";
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(0, 0, 0));
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    A.videoChild = CreateWindowExW(0, kClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 10, 10, parent, nullptr,
                                   GetModuleHandleW(nullptr), nullptr);
}

void placeVideoChild() {
    if (!A.videoChild) return;
    // Recompute layout for the current view first: the rects still hold the
    // previous view's geometry when this is called right after a view switch,
    // which would size the video host to a 1x1 window.
    if (A.hwnd) {
        RECT cr{};
        GetClientRect(A.hwnd, &cr);
        if (cr.right > 0 && cr.bottom > 0) g_rects = computeLayout(cr.right, cr.bottom);
    }
    if (A.view == View::Grid || A.sheetOpen) {
        ShowWindow(A.videoChild, SW_HIDE);
        return;
    }
    RECT r = g_rects.video;
    ShowWindow(A.videoChild, SW_SHOW);
    MoveWindow(A.videoChild, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_CREATE:
        A.hwnd = hwnd;
        ensureVideoChild(hwnd);
        SetTimer(hwnd, 1, 500, nullptr);
        return 0;

    case WM_APP_DISPATCH:
        uiRunPending();
        return 0;

    case WM_TIMER:
        A.caretOn = !A.caretOn;
        if (A.searchFocused) InvalidateRect(hwnd, nullptr, FALSE);
        if (A.sheetOpen && A.sheetPolling) pollSignIn();
        if (A.mpvProc && !mpvAlive()) {
            logLine("mpv exited unexpectedly");
            killMpv();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_SIZE: {
        g_rects = computeLayout(LOWORD(l), HIWORD(l));
        placeVideoChild();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        MINMAXINFO* mm = (MINMAXINFO*)l;
        mm->ptMinTrackSize.x = S(980);
        mm->ptMinTrackSize.y = S(620);
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        g_rects = computeLayout(rc.right, rc.bottom);

        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        paintAll(mem, rc.right, rc.bottom);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_MOUSEWHEEL:
        onWheel(GET_WHEEL_DELTA_WPARAM(w));
        return 0;

    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        onClick(p);
        return 0;
    }

    case WM_MOUSEMOVE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_KEYDOWN:
        onKey(w);
        return 0;

    case WM_CHAR:
        onChar((wchar_t)w);
        return 0;

    case WM_SETFOCUS:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, 1);
        uiShutdown();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

} // namespace

// ---------------------------------------------------------------------------
// Public entry points
// ---------------------------------------------------------------------------

HWND uiCreateWindow(HINSTANCE inst, int showCmd) {
    HDC screen = GetDC(nullptr);
    g_dpi = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(nullptr, screen);
    if (g_dpi <= 0) g_dpi = 96;
    makeFonts();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"SmarterTubeMain";
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(0, L"SmarterTubeMain", L"SmarterTube", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, S(1280), S(820), nullptr, nullptr, inst, nullptr);
    if (!hwnd) return nullptr;

    uiSetWindow(hwnd);
    g_rects = computeLayout(S(1280), S(820));

    loadStoredToken();
    A.signedIn = signedIn();
    A.account = accountLabel();

    ShowWindow(hwnd, showCmd);
    UpdateWindow(hwnd);
    SetFocus(hwnd);

    std::vector<std::string> miss = missingTools();
    if (!miss.empty()) {
        std::string list;
        for (size_t i = 0; i < miss.size(); ++i) {
            if (i) list += " and ";
            list += miss[i];
        }
        A.error = utf8ToWide("Missing " + list +
                             ". Put them next to SmarterTube.exe, or use the download that includes them.");
        A.errorIsInfo = false;
    }

    if (A.signedIn) loadTab("home");
    return hwnd;
}

void uiShutdown() {
    killMpv();
    if (A.ipc) {
        delete A.ipc;
        A.ipc = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(g_thumbMutex);
        for (auto& kv : g_thumbs) DeleteObject(kv.second);
        g_thumbs.clear();
    }
    destroyFonts();
}
