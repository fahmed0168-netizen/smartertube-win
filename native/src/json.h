// Minimal JSON reader. Enough for YouTube's InnerTube responses and yt-dlp's
// output, no dependencies.
#pragma once

#include <string>
#include <utility>
#include <vector>

struct JVal {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<JVal> arr;
    std::vector<std::pair<std::string, JVal>> obj;

    bool isObj() const { return type == Obj; }
    bool isArr() const { return type == Arr; }
    bool isStr() const { return type == Str; }

    // Member lookup, null when absent or not an object.
    const JVal* get(const char* key) const;
    const JVal* get(const std::string& key) const;
    std::string strOr(const char* key, const char* fallback = "") const;
    double numOr(const char* key, double fallback = 0) const;

    // Convenience: {"a":{"b":1}} via path({"a","b"}).
    const JVal* path(std::initializer_list<const char*> keys) const;
};

// Parses text into out. Returns false on malformed input.
bool jsonParse(const std::string& text, JVal& out);

// Escapes a string for embedding in JSON output.
std::string jsonEscape(const std::string& in);
