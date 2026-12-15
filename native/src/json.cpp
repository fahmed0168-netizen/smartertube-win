#include "json.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

struct Parser {
    const char* p;
    const char* end;
    int depth = 0;

    void ws() {
        while (p < end) {
            char c = *p;
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++p;
            } else {
                break;
            }
        }
    }

    bool lit(const char* s) {
        size_t n = std::strlen(s);
        if ((size_t)(end - p) < n || std::strncmp(p, s, n) != 0) return false;
        p += n;
        return true;
    }

    static void appendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += (char)cp;
        } else if (cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xF0 | (cp >> 18));
            out += (char)(0x80 | ((cp >> 12) & 0x3F));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }

    bool str(std::string& out) {
        if (p >= end || *p != '"') return false;
        ++p;
        out.clear();
        while (p < end) {
            unsigned char c = (unsigned char)*p++;
            if (c == '"') return true;
            if (c != '\\') {
                out += (char)c;
                continue;
            }
            if (p >= end) return false;
            char e = *p++;
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                if (end - p < 4) return false;
                unsigned cp = 0;
                for (int i = 0; i < 4; ++i) {
                    char h = *p++;
                    cp <<= 4;
                    if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                    else return false;
                }
                if (cp >= 0xD800 && cp <= 0xDBFF && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = 0;
                    const char* save = p;
                    p += 2;
                    bool ok = true;
                    for (int i = 0; i < 4; ++i) {
                        char h = *p++;
                        lo <<= 4;
                        if (h >= '0' && h <= '9') lo |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') lo |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') lo |= (unsigned)(h - 'A' + 10);
                        else { ok = false; break; }
                    }
                    if (ok && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else {
                        p = save;
                    }
                }
                appendUtf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool value(JVal& v) {
        if (++depth > 200) return false;
        ws();
        if (p >= end) return false;
        bool ok = true;
        char c = *p;
        if (c == '{') {
            v.type = JVal::Obj;
            ++p;
            ws();
            if (p < end && *p == '}') { ++p; --depth; return true; }
            while (ok) {
                ws();
                std::string key;
                if (!str(key)) { ok = false; break; }
                ws();
                if (p >= end || *p != ':') { ok = false; break; }
                ++p;
                JVal child;
                if (!value(child)) { ok = false; break; }
                v.obj.emplace_back(std::move(key), std::move(child));
                ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == '}') { ++p; break; }
                ok = false;
            }
        } else if (c == '[') {
            v.type = JVal::Arr;
            ++p;
            ws();
            if (p < end && *p == ']') { ++p; --depth; return true; }
            while (ok) {
                JVal child;
                if (!value(child)) { ok = false; break; }
                v.arr.emplace_back(std::move(child));
                ws();
                if (p < end && *p == ',') { ++p; continue; }
                if (p < end && *p == ']') { ++p; break; }
                ok = false;
            }
        } else if (c == '"') {
            v.type = JVal::Str;
            ok = str(v.str);
        } else if (c == 't') {
            v.type = JVal::Bool; v.b = true; ok = lit("true");
        } else if (c == 'f') {
            v.type = JVal::Bool; v.b = false; ok = lit("false");
        } else if (c == 'n') {
            v.type = JVal::Null; ok = lit("null");
        } else {
            const char* start = p;
            while (p < end && (std::strchr("+-.eE0123456789", *p) != nullptr)) ++p;
            if (p == start) return false;
            v.type = JVal::Num;
            v.num = std::strtod(std::string(start, p).c_str(), nullptr);
        }
        --depth;
        return ok;
    }
};

} // namespace

const JVal* JVal::get(const char* key) const {
    if (type != Obj) return nullptr;
    for (const auto& kv : obj) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

const JVal* JVal::get(const std::string& key) const { return get(key.c_str()); }

std::string JVal::strOr(const char* key, const char* fallback) const {
    const JVal* v = get(key);
    if (v && v->type == Str) return v->str;
    return fallback;
}

double JVal::numOr(const char* key, double fallback) const {
    const JVal* v = get(key);
    if (v && v->type == Num) return v->num;
    return fallback;
}

const JVal* JVal::path(std::initializer_list<const char*> keys) const {
    const JVal* cur = this;
    for (const char* k : keys) {
        if (!cur) return nullptr;
        cur = cur->get(k);
    }
    return cur;
}

bool jsonParse(const std::string& text, JVal& out) {
    Parser ps{text.c_str(), text.c_str() + text.size(), 0};
    out = JVal();
    if (!ps.value(out)) return false;
    return true;
}

std::string jsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char ch : in) {
        unsigned char c = (unsigned char)ch;
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += ch;
            }
        }
    }
    return out;
}
