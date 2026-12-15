// Small helpers: strings, paths, logging.
#pragma once

#include <string>

std::wstring utf8ToWide(const std::string& s);
std::string wideToUtf8(const std::wstring& s);

// App folder (next to the exe) and per-user data folder.
const std::wstring& appDir();
const std::wstring& dataDir();

// Creates the data folder if needed; call once at startup.
void ensureDataDirs();

// Appends a line to <data>\logs\app.log and echoes it when a console is attached.
void logLine(const char* fmt, ...);

std::string formatTimeNow();
