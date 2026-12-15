// YouTube data: search and streams through yt-dlp, signed-in feeds through
// InnerTube, plus the device-code sign-in and local settings.
#pragma once

#include <string>
#include <vector>

struct VideoItem {
    std::string id;
    std::string title;
    std::string channel;
    std::string thumb;
    int duration = 0;   // seconds, 0 when unknown
    long long views = 0;
    bool live = false;
};

struct Settings {
    std::string quality = "720";   // 1080 / 720 / 480 / 360
    int volume = 100;
    std::string renderer = "auto";
};

extern Settings g_settings;
void loadSettings();
void saveSettings();

// Tool locations (empty when missing).
std::string ytdlpPath();
std::string mpvPath();
std::vector<std::string> missingTools();

// --- yt-dlp --------------------------------------------------------------
bool searchVideos(const std::string& query, int limit, std::vector<VideoItem>& out, std::string& err);
bool resolveStream(const std::string& videoId, const std::string& quality, std::vector<std::string>& urls,
                   std::string& err);
std::string updateYtdlp();

// --- InnerTube (signed-in feeds) -----------------------------------------
bool feedBrowse(const std::string& browseId, std::vector<VideoItem>& out, std::string& err);
std::vector<VideoItem> parseFeedJson(const std::string& raw);

// --- sign-in -------------------------------------------------------------
struct DeviceFlow {
    std::string deviceCode;
    std::string userCode;
    std::string verificationUrl;
    int interval = 5;
    int expiresIn = 1800;
    std::string clientId;
    std::string clientSecret;
    unsigned long startedAt = 0;
};

enum class PollStatus { Pending, Done, Error };

bool startDeviceFlow(DeviceFlow& out, std::string& err);
PollStatus pollDeviceFlow(std::string& account, std::string& err);
bool accessToken(std::string& out, std::string& err);
bool signedIn();
std::string accountLabel();
void signOut();
void loadStoredToken();
void cancelDeviceFlow();
