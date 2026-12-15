#include "data.h"

#include <windows.h>
#include <wincrypt.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>

#include "json.h"
#include "net.h"
#include "util.h"

Settings g_settings;

namespace {

const char* kTvUserAgent =
    "Mozilla/5.0 (Linux; Android 9; AFTKA Build/PS7229) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/88.0.4324.181 Safari/537.36";
const char* kTvClientVersion = "7.20250101.10.00";
const char* kDeviceScope = "http://gdata.youtube.com";
const char* kDeviceGrant = "http://oauth.net/grant_type/device/1.0";
const char* kFallbackClientId = "861556708454-d6dlm3lh05idd8npek18k6be8ba3oc68";
const char* kFallbackClientSecret = "SboVhoG9s0rNafixCSGGKXAT";

// Sign-in state, guarded by one mutex.
std::mutex g_authMutex;
std::string g_refreshToken;
std::string g_clientId;
std::string g_clientSecret;
std::string g_accessToken;
unsigned long g_accessExpiry = 0;
std::string g_account;
DeviceFlow g_flow;
bool g_flowActive = false;

std::mutex g_visitorMutex;
std::string g_visitorData;

std::wstring settingsPath() { return dataDir() + L"\\settings.json"; }
std::wstring tokenPath() { return dataDir() + L"\\auth.bin"; }
std::wstring deviceIdPath() { return dataDir() + L"\\device-id"; }

std::string exeDirUtf8() { return wideToUtf8(appDir()); }

bool fileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string joinPath(const std::string& dir, const std::string& rel) {
    if (dir.empty()) return rel;
    char sep = '\\';
    if (!dir.empty() && (dir.back() == '\\' || dir.back() == '/')) sep = 0;
    return sep ? dir + sep + rel : dir + rel;
}

std::wstring quote(const std::string& s) { return L"\"" + utf8ToWide(s) + L"\""; }

// --- DPAPI ---------------------------------------------------------------

std::vector<unsigned char> sealBytes(const std::string& plain) {
    DATA_BLOB in{(DWORD)plain.size(), (BYTE*)plain.data()};
    DATA_BLOB out{0, nullptr};
    std::vector<unsigned char> result;
    if (CryptProtectData(&in, L"SmarterTubeWin", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        result.assign(out.pbData, out.pbData + out.cbData);
        LocalFree(out.pbData);
    }
    return result;
}

bool openBytes(const std::vector<unsigned char>& sealed, std::string& plain) {
    if (sealed.empty()) return false;
    DATA_BLOB in{(DWORD)sealed.size(), (BYTE*)sealed.data()};
    DATA_BLOB out{0, nullptr};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return false;
    }
    plain.assign((char*)out.pbData, out.cbData);
    LocalFree(out.pbData);
    return true;
}

bool writeAll(const std::wstring& path, const void* data, size_t len) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(h, data, (DWORD)len, &written, nullptr);
    CloseHandle(h);
    return ok && written == len;
}

bool readAll(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[8192];
    DWORD got = 0;
    out.clear();
    while (ReadFile(h, buf, sizeof buf, &got, nullptr) && got > 0) out.append(buf, got);
    CloseHandle(h);
    return true;
}

// --- InnerTube helpers ---------------------------------------------------

void refreshVisitorData() {
    HttpResult r = httpRequest(L"GET", L"https://www.youtube.com/tv", "", {}, 20000);
    if (!r.ok) return;
    // "visitorData":"..."
    size_t pos = r.body.find("\"visitorData\":\"");
    if (pos == std::string::npos) return;
    pos += 15;
    size_t end = r.body.find('"', pos);
    if (end == std::string::npos) return;
    std::lock_guard<std::mutex> lock(g_visitorMutex);
    g_visitorData = r.body.substr(pos, end - pos);
}

std::string visitorData() {
    {
        std::lock_guard<std::mutex> lock(g_visitorMutex);
        if (!g_visitorData.empty()) return g_visitorData;
    }
    refreshVisitorData();
    std::lock_guard<std::mutex> lock(g_visitorMutex);
    return g_visitorData;
}

std::string innerTubeContext() {
    std::string vd = visitorData();
    std::string ctx = "{\"client\":{\"clientName\":\"TVHTML5\",\"clientVersion\":\"";
    ctx += kTvClientVersion;
    ctx += "\",\"hl\":\"en\",\"gl\":\"US\"";
    if (!vd.empty()) ctx += ",\"visitorData\":\"" + jsonEscape(vd) + "\"";
    ctx += "}}";
    return ctx;
}

Headers innerTubeHeaders(bool withAuth) {
    Headers h;
    std::string vd = visitorData();
    if (!vd.empty()) h.emplace_back(L"X-Goog-Visitor-Id", utf8ToWide(vd));
    h.emplace_back(L"X-YouTube-Client-Name", L"7");
    h.emplace_back(L"X-YouTube-Client-Version", utf8ToWide(kTvClientVersion));
    h.emplace_back(L"User-Agent", utf8ToWide(kTvUserAgent));
    h.emplace_back(L"Origin", L"https://www.youtube.com");
    h.emplace_back(L"Referer", L"https://www.youtube.com/tv");
    if (withAuth) {
        std::string tok;
        std::string err;
        if (accessToken(tok, err)) {
            h.emplace_back(L"Authorization", utf8ToWide("Bearer " + tok));
        }
    }
    return h;
}

// Client credentials live in YouTube's own TV page bundle. Read them at run
// time so a rotation does not break sign-in.
bool discoverClient(std::string& id, std::string& secret) {
    HttpResult page = httpRequest(L"GET", L"https://www.youtube.com/tv", "", {}, 20000);
    if (!page.ok) return false;
    std::string jsUrl;
    size_t p = page.body.find("id=\"base-js\" src=\"");
    if (p != std::string::npos) {
        p += 17;
        size_t e = page.body.find('"', p);
        if (e != std::string::npos) jsUrl = page.body.substr(p, e - p);
    }
    if (jsUrl.empty()) {
        size_t m = page.body.find("m=base");
        if (m == std::string::npos) return false;
        size_t start = page.body.rfind("'", m);
        size_t start2 = page.body.rfind("\"", m);
        if (start != std::string::npos && (start2 == std::string::npos || start > start2)) {
            jsUrl = page.body.substr(start + 1, m - start - 1 + 6);
        } else if (start2 != std::string::npos) {
            jsUrl = page.body.substr(start2 + 1, m - start2 - 1 + 6);
        }
    }
    if (jsUrl.empty()) return false;
    if (jsUrl[0] == '/') jsUrl = "https://www.youtube.com" + jsUrl;
    HttpResult js = httpRequest(L"GET", utf8ToWide(jsUrl), "", {}, 30000);
    if (!js.ok) return false;
    size_t c = js.body.find("clientId:\"");
    if (c == std::string::npos) return false;
    c += 10;
    size_t ce = js.body.find("\"", c);
    if (ce == std::string::npos) return false;
    std::string cid = js.body.substr(c, ce - c);
    if (cid.find(".apps.googleusercontent.com") == std::string::npos) return false;
    // The secret is the next ":"value" pair after the client id.
    size_t after = js.body.find(':', ce);
    if (after == std::string::npos) return false;
    size_t q1 = js.body.find('"', after);
    if (q1 == std::string::npos) return false;
    size_t q2 = js.body.find('"', q1 + 1);
    if (q2 == std::string::npos) return false;
    id = cid;
    secret = js.body.substr(q1 + 1, q2 - q1 - 1);
    return !secret.empty();
}

void clientCredentials(std::string& id, std::string& secret) {
    {
        std::lock_guard<std::mutex> lock(g_authMutex);
        if (!g_clientId.empty()) {
            id = g_clientId;
            secret = g_clientSecret;
            return;
        }
    }
    std::string cid, csec;
    if (discoverClient(cid, csec)) {
        logLine("oauth client discovered: %s", cid.c_str());
        id = cid;
        secret = csec;
        return;
    }
    logLine("oauth client discovery failed, using the built-in fallback");
    id = kFallbackClientId;
    secret = kFallbackClientSecret;
}

std::string deviceId() {
    std::string v;
    if (readAll(deviceIdPath(), v) && v.size() > 8) return v;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%lu-%lu", GetTickCount(), (unsigned long)time(nullptr));
    writeAll(deviceIdPath(), buf, std::strlen(buf));
    return buf;
}

bool isVideoId(const std::string& s);

std::string pickStr(const JVal& v, std::initializer_list<const char*> keys) {
    for (const char* k : keys) {
        const JVal* m = v.get(k);
        if (m && m->isStr() && !m->str.empty()) return m->str;
    }
    return "";
}

std::string titleOf(const JVal& v) {
    const JVal* t = v.get("title");
    if (!t) t = v.get("headline");
    if (t) {
        const JVal* c = t->get("content");
        if (c && c->isStr()) return c->str;
        const JVal* s = t->get("simpleText");
        if (s && s->isStr()) return s->str;
        const JVal* runs = t->get("runs");
        if (runs && runs->isArr() && !runs->arr.empty()) {
            const JVal* t0 = runs->arr[0].get("text");
            if (t0 && t0->isStr()) return t0->str;
        }
    }
    const JVal* lock = v.path({"metadata", "lockupMetadataViewModel", "title"});
    if (lock) {
        if (const JVal* c = lock->get("content"); c && c->isStr()) return c->str;
        if (const JVal* s2 = lock->get("simpleText"); s2 && s2->isStr()) return s2->str;
    }
    const JVal* tile = v.path({"metadata", "tileMetadataRenderer", "title"});
    if (tile) {
        if (const JVal* s2 = tile->get("simpleText"); s2 && s2->isStr()) return s2->str;
        if (const JVal* c = tile->get("content"); c && c->isStr()) return c->str;
        if (const JVal* runs = tile->get("runs"); runs && runs->isArr() && !runs->arr.empty()) {
            if (const JVal* t0 = runs->arr[0].get("text"); t0 && t0->isStr()) return t0->str;
        }
    }
    if (const JVal* hdr = v.path({"header", "tileHeaderRenderer", "headline"})) {
        if (const JVal* s2 = hdr->get("simpleText"); s2 && s2->isStr()) return s2->str;
    }
    return "";
}

// First video id anywhere inside this object, preferring contentId.
std::string findVideoIdIn(const JVal& v, int depth) {
    if (depth > 6) return "";
    if (!v.isObj() && !v.isArr()) return "";
    if (v.isObj()) {
        for (const char* k : {"contentId", "videoId", "videoID"}) {
            if (const JVal* m = v.get(k); m && m->isStr() && isVideoId(m->str)) return m->str;
        }
        for (const auto& kv : v.obj) {
            std::string r = findVideoIdIn(kv.second, depth + 1);
            if (!r.empty()) return r;
        }
        return "";
    }
    for (const auto& e : v.arr) {
        std::string r = findVideoIdIn(e, depth + 1);
        if (!r.empty()) return r;
    }
    return "";
}

// A video tile: it carries a title and either its own id or the content+metadata
// pair every YouTube tile renderer uses. Page-level containers have a title but
// not that pair, so they are skipped instead of swallowing the whole feed.
bool looksLikeTile(const JVal& v) {
    if (v.get("contentId") || v.get("videoId")) return true;
    return v.get("content") && v.get("metadata");
}

void collectStrings(const JVal& v, std::vector<std::string>& out, int limit) {
    if ((int)out.size() >= limit) return;
    if (v.isStr()) {
        out.push_back(v.str);
        return;
    }
    if (v.isArr()) {
        for (const auto& e : v.arr) collectStrings(e, out, limit);
        return;
    }
    if (v.isObj()) {
        for (const auto& kv : v.obj) collectStrings(kv.second, out, limit);
    }
}

bool looksLikeDuration(const std::string& s) {
    if (s.size() < 3 || s.size() > 8) return false;
    int colons = 0;
    for (char c : s) {
        if (c == ':') ++colons;
        else if (c < '0' || c > '9') return false;
    }
    return colons >= 1;
}

int parseDuration(const std::string& s) {
    int total = 0;
    std::string part;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == ':') {
            total = total * 60 + std::atoi(part.c_str());
            part.clear();
        } else {
            part += s[i];
        }
    }
    return total;
}

long long humanNumber(const std::string& raw) {
    std::string s = raw;
    long long mult = 1;
    if (!s.empty()) {
        char last = (char)toupper((unsigned char)s.back());
        if (last == 'K' || last == 'M' || last == 'B') {
            mult = (last == 'K') ? 1000 : (last == 'M' ? 1000000 : 1000000000);
            s.pop_back();
        }
    }
    for (char& c : s) {
        if (c == ',') c = '.';
    }
    return (long long)(std::atof(s.c_str()) * (double)mult);
}

long long viewsOf(const std::vector<std::string>& strs) {
    for (const auto& s : strs) {
        std::string low = s;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)tolower(c); });
        if (low.find("view") == std::string::npos) continue;
        size_t sp = low.find(' ');
        if (sp == std::string::npos) continue;
        return humanNumber(low.substr(0, sp));
    }
    return 0;
}

std::string channelOf(const JVal& v, const std::string& title, const std::vector<std::string>& strs) {
    const JVal* owner = v.get("ownerText");
    if (!owner) owner = v.get("shortBylineText");
    if (owner) {
        const JVal* runs = owner->get("runs");
        if (runs && runs->isArr() && !runs->arr.empty()) {
            const JVal* t0 = runs->arr[0].get("text");
            if (t0 && t0->isStr()) return t0->str;
        }
    }
    // TV tiles carry the channel in metadata rows.
    if (const JVal* rows = v.path({"metadata", "tileMetadataRenderer", "metadataRows"}); rows && rows->isArr()) {
        for (const auto& row : rows->arr) {
            if (const JVal* parts = row.get("metadataParts"); parts && parts->isArr()) {
                for (const auto& part : parts->arr) {
                    if (const JVal* txt = part.path({"text", "simpleText"}); txt && txt->isStr()) {
                        std::string cand = txt->str;
                        if (cand != title && cand.size() > 1 && cand.size() < 60 &&
                            cand.find("view") == std::string::npos) {
                            return cand;
                        }
                    }
                }
            }
        }
    }
    for (const auto& s : strs) {
        if (s == title || s.size() < 2 || s.size() > 60) continue;
        // Skip enum-ish style tokens such as TILE_STYLE_YTLR_DEFAULT.
        bool enumish = true;
        for (char c : s) {
            if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) { enumish = false; break; }
        }
        if (enumish) continue;
        if (s.rfind("http", 0) == 0 || s.find("://") != std::string::npos) continue;
        if (s.find("/vi/") != std::string::npos) continue;
        std::string low2 = s;
        std::transform(low2.begin(), low2.end(), low2.begin(), [](unsigned char c) { return (char)tolower(c); });
        if (low2.find(" second") != std::string::npos || low2.find(" minute") != std::string::npos ||
            low2.find(" hour") != std::string::npos || low2.find("view") != std::string::npos ||
            low2.find(" ago") != std::string::npos || low2.find("subscriber") != std::string::npos) {
            continue;
        }
        std::string low = s;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return (char)tolower(c); });
        if (low.find("view") != std::string::npos) continue;
        if (low.find(" ago") != std::string::npos) continue;
        if (low.find("subscriber") != std::string::npos) continue;
        if (looksLikeDuration(s)) continue;
        return s;
    }
    return "";
}

bool isVideoId(const std::string& s) {
    if (s.size() != 11) return false;
    for (char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

void walkForVideos(const JVal& v, std::vector<VideoItem>& out, std::set<std::string>& seen, int depth) {
    if (depth > 200) return;
    if (v.isArr()) {
        for (const auto& e : v.arr) walkForVideos(e, out, seen, depth + 1);
        return;
    }
    if (!v.isObj()) return;

    std::string title = titleOf(v);
    if (!title.empty() && looksLikeTile(v)) {
        std::string id = findVideoIdIn(v, 0);
        if (!id.empty() && !seen.count(id)) {
            std::vector<std::string> strs;
            collectStrings(v, strs, 60);
            VideoItem it;
            it.id = id;
            it.title = title;
            it.channel = channelOf(v, title, strs);
            it.views = viewsOf(strs);
            for (const auto& s : strs) {
                if (looksLikeDuration(s)) {
                    it.duration = parseDuration(s);
                    break;
                }
            }
            it.thumb = "https://i.ytimg.com/vi/" + id + "/mqdefault.jpg";
            for (const auto& s : strs) {
                size_t p = s.find("https://i.ytimg.com/vi/");
                if (p != std::string::npos) {
                    size_t e = s.find(".jpg", p);
                    if (e != std::string::npos) {
                        it.thumb = s.substr(p, e - p + 4);
                        break;
                    }
                }
            }
            seen.insert(id);
            out.push_back(it);
        }
        if (!id.empty()) return; // handled this tile, do not descend further
    }
    for (const auto& kv : v.obj) walkForVideos(kv.second, out, seen, depth + 1);
}

} // namespace

// --- settings ------------------------------------------------------------

void loadSettings() {
    std::string raw;
    if (!readAll(settingsPath(), raw)) return;
    JVal v;
    if (!jsonParse(raw, v)) return;
    if (v.get("quality") && v.get("quality")->isStr()) g_settings.quality = v.get("quality")->str;
    if (v.get("volume") && v.get("volume")->type == JVal::Num) g_settings.volume = (int)v.get("volume")->num;
    if (v.get("renderer") && v.get("renderer")->isStr()) g_settings.renderer = v.get("renderer")->str;
}

void saveSettings() {
    std::string out = "{\"quality\":\"" + jsonEscape(g_settings.quality) + "\",\"volume\":" +
                      std::to_string(g_settings.volume) + ",\"renderer\":\"" + jsonEscape(g_settings.renderer) +
                      "\"}";
    writeAll(settingsPath(), out.data(), out.size());
}

// --- tools ---------------------------------------------------------------

std::string ytdlpPath() {
    const char* names[] = {"yt-dlp.exe", "bin\\yt-dlp.exe"};
    std::string dir = exeDirUtf8();
    for (const char* n : names) {
        std::string p = joinPath(dir, n);
        if (fileExists(utf8ToWide(p))) return p;
    }
    std::string dataPath = wideToUtf8(dataDir() + L"\\bin\\yt-dlp.exe");
    if (fileExists(utf8ToWide(dataPath))) return dataPath;
    return "";
}

std::string mpvPath() {
    const char* names[] = {"mpv.exe", "mpv\\mpv.exe"};
    std::string dir = exeDirUtf8();
    for (const char* n : names) {
        std::string p = joinPath(dir, n);
        if (fileExists(utf8ToWide(p))) return p;
    }
    std::string dataPath = wideToUtf8(dataDir() + L"\\mpv\\mpv.exe");
    if (fileExists(utf8ToWide(dataPath))) return dataPath;
    return "";
}

std::vector<std::string> missingTools() {
    std::vector<std::string> miss;
    if (ytdlpPath().empty()) miss.push_back("bin\\yt-dlp.exe");
    if (mpvPath().empty()) miss.push_back("mpv\\mpv.exe");
    return miss;
}

// --- yt-dlp --------------------------------------------------------------

bool searchVideos(const std::string& query, int limit, std::vector<VideoItem>& out, std::string& err) {
    std::string exe = ytdlpPath();
    if (exe.empty()) {
        err = "yt-dlp is missing";
        return false;
    }
    if (limit <= 0 || limit > 30) limit = 15;
    std::wstring cmd = quote(exe) + L" --flat-playlist -J --no-warnings --ignore-config \"ytsearch" +
                       utf8ToWide(std::to_string(limit)) + L":" + utf8ToWide(query) + L"\"";
    logLine("search: %s", wideToUtf8(cmd).c_str());
    ProcResult pr = runProcess(cmd, 60000);
    if (!pr.started) {
        err = "could not start yt-dlp";
        return false;
    }
    JVal v;
    if (!jsonParse(pr.out, v)) {
        err = pr.out.empty() ? "yt-dlp returned nothing" : "unexpected output from yt-dlp";
        logLine("search parse failed: %s", pr.out.substr(0, 300).c_str());
        return false;
    }
    const JVal* entries = v.get("entries");
    if (!entries || !entries->isArr()) {
        err = "no results";
        return false;
    }
    out.clear();
    for (const auto& e : entries->arr) {
        std::string id = pickStr(e, {"id"});
        if (!isVideoId(id)) continue;
        VideoItem it;
        it.id = id;
        it.title = pickStr(e, {"title"});
        it.channel = pickStr(e, {"uploader", "channel"});
        const JVal* d = e.get("duration");
        if (d && d->type == JVal::Num) it.duration = (int)d->num;
        const JVal* vc = e.get("view_count");
        if (vc && vc->type == JVal::Num) it.views = (long long)vc->num;
        const JVal* live = e.get("is_live");
        if (live && live->type == JVal::Bool) it.live = live->b;
        it.thumb = "https://i.ytimg.com/vi/" + id + "/mqdefault.jpg";
        out.push_back(it);
    }
    if (out.empty()) {
        err = "no results";
        return false;
    }
    return true;
}

bool resolveStream(const std::string& videoId, const std::string& quality, std::vector<std::string>& urls,
                   std::string& err) {
    std::string exe = ytdlpPath();
    if (exe.empty()) {
        err = "yt-dlp is missing";
        return false;
    }
    std::string h = (quality == "1080" || quality == "720" || quality == "480" || quality == "360") ? quality : "720";
    std::string format = "bv*[vcodec^=avc1][height<=" + h + "]+ba[ext=m4a]/bv*[vcodec^=avc1][height<=" + h +
                         "]+ba/b[height<=" + h + "]";
    std::wstring cmd = quote(exe) + L" -g --no-warnings --ignore-config --no-playlist -f \"" +
                       utf8ToWide(format) + L"\" \"https://www.youtube.com/watch?v=" + utf8ToWide(videoId) + L"\"";
    logLine("resolve %s (%s)", videoId.c_str(), format.c_str());
    ProcResult pr = runProcess(cmd, 120000);
    urls.clear();
    size_t pos = 0;
    while (pos <= pr.out.size()) {
        size_t nl = pr.out.find('\n', pos);
        std::string line = pr.out.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        // Windows pipes end lines with \r\n; a URL with a stray \r is rejected
        // by the player's HTTP client, so trim every kind of trailing space.
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.pop_back();
        }
        if (line.rfind("http", 0) == 0) urls.push_back(line);
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    if (urls.empty()) {
        err = pr.out.empty() ? "yt-dlp produced no stream" : pr.out.substr(0, 200);
        logLine("resolve failed: %s", err.c_str());
        return false;
    }
    return true;
}

std::string updateYtdlp() {
    std::string exe = ytdlpPath();
    if (exe.empty()) return "yt-dlp is missing";
    ProcResult pr = runProcess(quote(exe) + L" -U", 180000);
    std::string out = pr.out;
    if (out.empty()) out = pr.timedOut ? "timed out" : "no output";
    logLine("yt-dlp update: %s", out.substr(0, 200).c_str());
    return out;
}

// --- InnerTube -----------------------------------------------------------

std::vector<VideoItem> parseFeedJson(const std::string& raw) {
    std::vector<VideoItem> out;
    std::set<std::string> seen;
    JVal v;
    if (!jsonParse(raw, v)) return out;
    walkForVideos(v, out, seen, 0);
    return out;
}

bool feedBrowse(const std::string& browseId, std::vector<VideoItem>& out, std::string& err) {
    std::string tok;
    if (!accessToken(tok, err)) return false;
    std::string body = "{\"context\":" + innerTubeContext() + ",\"browseId\":\"" + jsonEscape(browseId) + "\"}";
    HttpResult r = httpRequest(L"POST", L"https://www.youtube.com/youtubei/v1/browse?prettyPrint=false", body,
                               innerTubeHeaders(true), 30000);
    if (!r.ok) {
        err = r.error;
        logLine("browse %s failed: %s", browseId.c_str(), r.error.c_str());
        std::string path = wideToUtf8(dataDir() + L"\\logs\\feed-" + utf8ToWide(browseId) + L".json");
        writeAll(utf8ToWide(path), r.body.data(), r.body.size());
        return false;
    }
    std::string path = wideToUtf8(dataDir() + L"\\logs\\feed-" + utf8ToWide(browseId) + L".json");
    writeAll(utf8ToWide(path), r.body.data(), r.body.size());
    out = parseFeedJson(r.body);
    if (out.empty()) {
        err = "the feed came back empty";
        return false;
    }
    return true;
}

// --- sign-in -------------------------------------------------------------

bool startDeviceFlow(DeviceFlow& out, std::string& err) {
    std::string id, secret;
    clientCredentials(id, secret);
    std::string body = "{\"client_id\":\"" + jsonEscape(id) + "\",\"device_id\":\"" + jsonEscape(deviceId()) +
                       "\",\"model_name\":\"ytlr::\",\"scope\":\"" + kDeviceScope + "\"}";
    HttpResult r = httpRequest(L"POST", L"https://www.youtube.com/o/oauth2/device/code", body, {}, 30000);
    JVal v;
    if (!r.ok || !jsonParse(r.body, v)) {
        err = r.error.empty() ? "could not reach Google" : r.error;
        logLine("device code request failed: %s %s", err.c_str(), r.body.substr(0, 200).c_str());
        return false;
    }
    out.deviceCode = pickStr(v, {"device_code"});
    out.userCode = pickStr(v, {"user_code"});
    out.verificationUrl = pickStr(v, {"verification_url"});
    const JVal* iv = v.get("interval");
    if (iv && iv->type == JVal::Num) out.interval = (int)iv->num;
    const JVal* ex = v.get("expires_in");
    if (ex && ex->type == JVal::Num) out.expiresIn = (int)ex->num;
    if (out.interval <= 0) out.interval = 5;
    if (out.expiresIn <= 0) out.expiresIn = 1800;
    if (out.verificationUrl.empty()) out.verificationUrl = "https://www.google.com/device";
    if (out.deviceCode.empty() || out.userCode.empty()) {
        err = "Google did not return a code";
        return false;
    }
    out.clientId = id;
    out.clientSecret = secret;
    out.startedAt = GetTickCount();
    {
        std::lock_guard<std::mutex> lock(g_authMutex);
        g_flow = out;
        g_flowActive = true;
    }
    logLine("device flow started, code issued, expires in %ds", out.expiresIn);
    return true;
}

void cancelDeviceFlow() {
    std::lock_guard<std::mutex> lock(g_authMutex);
    g_flowActive = false;
}

PollStatus pollDeviceFlow(std::string& account, std::string& err) {
    DeviceFlow flow;
    {
        std::lock_guard<std::mutex> lock(g_authMutex);
        if (!g_flowActive) {
            err = "no sign-in in progress";
            return PollStatus::Error;
        }
        flow = g_flow;
    }
    if (GetTickCount() - flow.startedAt > (unsigned long)(flow.expiresIn * 1000 + 300000)) {
        cancelDeviceFlow();
        err = "the code expired, press Sign in again";
        return PollStatus::Error;
    }
    std::string body = "{\"code\":\"" + jsonEscape(flow.deviceCode) + "\",\"client_id\":\"" +
                       jsonEscape(flow.clientId) + "\",\"client_secret\":\"" + jsonEscape(flow.clientSecret) +
                       "\",\"grant_type\":\"" + kDeviceGrant + "\"}";
    HttpResult r = httpRequest(L"POST", L"https://www.youtube.com/o/oauth2/token", body, {}, 30000);
    JVal v;
    if (!jsonParse(r.body, v)) {
        err = "unexpected answer from Google";
        return PollStatus::Error;
    }
    std::string code = pickStr(v, {"error"});
    if (code == "authorization_pending" || code == "slow_down") return PollStatus::Pending;
    if (code == "access_denied") {
        cancelDeviceFlow();
        err = "the code was declined";
        return PollStatus::Error;
    }
    if (code == "expired_token") {
        cancelDeviceFlow();
        err = "the code expired, press Sign in again";
        return PollStatus::Error;
    }
    if (!code.empty()) {
        err = pickStr(v, {"error_description"});
        if (err.empty()) err = code;
        return PollStatus::Error;
    }
    std::string access = pickStr(v, {"access_token"});
    std::string refresh = pickStr(v, {"refresh_token"});
    if (access.empty() || refresh.empty()) {
        err = "Google did not return a token";
        return PollStatus::Error;
    }
    {
        std::lock_guard<std::mutex> lock(g_authMutex);
        g_refreshToken = refresh;
        g_clientId = flow.clientId;
        g_clientSecret = flow.clientSecret;
        g_accessToken = access;
        const JVal* ex = v.get("expires_in");
        int secs = (ex && ex->type == JVal::Num) ? (int)ex->num : 3600;
        if (secs < 60) secs = 60;
        g_accessExpiry = GetTickCount() + (unsigned long)secs * 1000;
        g_flowActive = false;
    }

    // Remember the account name for the header, best effort.
    account.clear();
    {
        HttpResult who = httpRequest(L"POST", L"https://www.youtube.com/youtubei/v1/account/accounts_list?prettyPrint=false",
                                     "{\"context\":" + innerTubeContext() + "}",
                                     {std::make_pair(L"Authorization", utf8ToWide("Bearer " + access)),
                                      std::make_pair(L"X-Goog-Visitor-Id", utf8ToWide(visitorData()))},
                                     15000);
        if (who.ok) {
            JVal w;
            if (jsonParse(who.body, w)) {
                std::vector<std::string> strs;
                collectStrings(w, strs, 200);
                for (const auto& s : strs) {
                    if (s.find("@") != std::string::npos && s.size() < 80) {
                        account = s;
                        break;
                    }
                }
            }
        }
    }

    // Persist: DPAPI-sealed JSON.
    std::string plain = "{\"refresh_token\":\"" + jsonEscape(refresh) + "\",\"client_id\":\"" +
                        jsonEscape(flow.clientId) + "\",\"client_secret\":\"" + jsonEscape(flow.clientSecret) +
                        "\",\"account\":\"" + jsonEscape(account) + "\"}";
    std::vector<unsigned char> sealed = sealBytes(plain);
    if (sealed.empty()) {
        logLine("token sealing failed");
        err = "signed in, but the token could not be saved";
        return PollStatus::Error;
    }
    if (!writeAll(tokenPath(), sealed.data(), sealed.size())) {
        err = "signed in, but the token file could not be written";
        return PollStatus::Error;
    }
    {
        std::lock_guard<std::mutex> lock(g_authMutex);
        g_account = account;
    }
    logLine("signed in; token stored encrypted");
    return PollStatus::Done;
}

bool accessToken(std::string& out, std::string& err) {
    std::lock_guard<std::mutex> lock(g_authMutex);
    if (g_refreshToken.empty()) {
        err = "not signed in";
        return false;
    }
    if (!g_accessToken.empty() && GetTickCount() + 120000 < g_accessExpiry) {
        out = g_accessToken;
        return true;
    }
    std::string body = "{\"refresh_token\":\"" + jsonEscape(g_refreshToken) + "\",\"client_id\":\"" +
                       jsonEscape(g_clientId) + "\",\"client_secret\":\"" + jsonEscape(g_clientSecret) +
                       "\",\"grant_type\":\"refresh_token\"}";
    HttpResult r = httpRequest(L"POST", L"https://www.youtube.com/o/oauth2/token", body, {}, 30000);
    JVal v;
    if (!jsonParse(r.body, v)) {
        err = "could not refresh the sign-in";
        return false;
    }
    std::string tok = pickStr(v, {"access_token"});
    if (tok.empty()) {
        std::string code = pickStr(v, {"error"});
        err = (code == "invalid_grant") ? "the saved sign-in is no longer valid, sign in again"
                                        : "could not refresh the sign-in";
        return false;
    }
    g_accessToken = tok;
    const JVal* ex = v.get("expires_in");
    int secs = (ex && ex->type == JVal::Num) ? (int)ex->num : 3600;
    if (secs < 60) secs = 60;
    g_accessExpiry = GetTickCount() + (unsigned long)secs * 1000;
    out = tok;
    return true;
}

bool signedIn() {
    std::lock_guard<std::mutex> lock(g_authMutex);
    return !g_refreshToken.empty();
}

std::string accountLabel() {
    std::lock_guard<std::mutex> lock(g_authMutex);
    return g_account;
}

void signOut() {
    {
        std::lock_guard<std::mutex> lock(g_authMutex);
        g_refreshToken.clear();
        g_accessToken.clear();
        g_accessExpiry = 0;
        g_account.clear();
        g_flowActive = false;
    }
    DeleteFileW(tokenPath().c_str());
    logLine("signed out; token file deleted");
}

void loadStoredToken() {
    std::string raw;
    if (!readAll(tokenPath(), raw)) return;
    std::vector<unsigned char> sealed(raw.begin(), raw.end());
    std::string plain;
    if (!openBytes(sealed, plain)) {
        logLine("stored sign-in could not be decrypted; ignoring it");
        return;
    }
    JVal v;
    if (!jsonParse(plain, v)) return;
    std::lock_guard<std::mutex> lock(g_authMutex);
    g_refreshToken = pickStr(v, {"refresh_token"});
    g_clientId = pickStr(v, {"client_id"});
    g_clientSecret = pickStr(v, {"client_secret"});
    g_account = pickStr(v, {"account"});
    if (!g_refreshToken.empty()) logLine("stored sign-in loaded");
}
