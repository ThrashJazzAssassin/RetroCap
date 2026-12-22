#pragma once

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace retrocap {

inline std::string jsonEscape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

namespace detail {

inline size_t findJsonValueStart(const std::string& json, const char* key) noexcept {
    if (!key || !key[0]) {
        return std::string::npos;
    }
    const std::string needle = std::string("\"") + key + "\"";
    size_t searchFrom = 0;
    while (searchFrom < json.size()) {
        const size_t pos = json.find(needle, searchFrom);
        if (pos == std::string::npos) {
            return std::string::npos;
        }
        size_t i = pos + needle.size();
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) {
            ++i;
        }
        if (i < json.size() && json[i] == ':') {
            ++i;
            while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) {
                ++i;
            }
            return (i < json.size()) ? i : std::string::npos;
        }
        searchFrom = pos + needle.size();
    }
    return std::string::npos;
}

} // namespace detail

inline bool jsonExtractString(const std::string& json, const char* key, std::string& out) {
    size_t i = detail::findJsonValueStart(json, key);
    if (i == std::string::npos || json[i] != '"') {
        return false;
    }
    ++i;
    std::string result;
    while (i < json.size()) {
        const char c = json[i++];
        if (c == '"') {
            out = std::move(result);
            return true;
        }
        if (c == '\\') {
            if (i >= json.size()) {
                return false;
            }
            const char esc = json[i++];
            switch (esc) {
                case '"':  result.push_back('"'); break;
                case '\\': result.push_back('\\'); break;
                case '/':  result.push_back('/'); break;
                case 'n':  result.push_back('\n'); break;
                case 'r':  result.push_back('\r'); break;
                case 't':  result.push_back('\t'); break;
                case 'b':  result.push_back('\b'); break;
                case 'f':  result.push_back('\f'); break;
                case 'u': {
                    if (i + 4 > json.size()) {
                        return false;
                    }
                    char hex[5] = { json[i], json[i + 1], json[i + 2], json[i + 3], '\0' };
                    i += 4;
                    char* end = nullptr;
                    const unsigned long code = std::strtoul(hex, &end, 16);
                    if (end == hex + 4 && code < 0x80ul) {
                        result.push_back(static_cast<char>(code));
                    } else {
                        result.push_back('?');
                    }
                    break;
                }
                default:
                    result.push_back(esc);
                    break;
            }
        } else {
            result.push_back(c);
        }
    }
    return false;
}

inline bool jsonExtractNumber(const std::string& json, const char* key, double& out) noexcept {
    const size_t i = detail::findJsonValueStart(json, key);
    if (i == std::string::npos) {
        return false;
    }
    const char* start = json.c_str() + i;
    char* end = nullptr;
    const double val = std::strtod(start, &end);
    if (end == start || !std::isfinite(val)) {
        return false;
    }
    out = val;
    return true;
}

inline bool jsonExtractInt(const std::string& json, const char* key, int& out) noexcept {
    double val = 0.0;
    if (!jsonExtractNumber(json, key, val)) {
        return false;
    }
    out = static_cast<int>(std::llround(val));
    return true;
}

inline bool jsonExtractBool(const std::string& json, const char* key, bool& out) noexcept {
    const size_t i = detail::findJsonValueStart(json, key);
    if (i == std::string::npos) {
        return false;
    }
    if (json.compare(i, 4, "true") == 0) {
        out = true;
        return true;
    }
    if (json.compare(i, 5, "false") == 0) {
        out = false;
        return true;
    }
    return false;
}

} // namespace retrocap
