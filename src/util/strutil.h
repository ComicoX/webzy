#pragma once
#include "platform/portable.h"
#include <cstdint>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace util {

inline std::string lowercase_trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n\f\v");
    if (first == std::string_view::npos || text.find('\0') != std::string_view::npos) return {};
    const auto last = text.find_last_not_of(" \t\r\n\f\v");
    std::string result(text.substr(first, last - first + 1));
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
        return c < 128 ? static_cast<char>(std::tolower(c)) : static_cast<char>(c);
    });
    return result;
}

// RFC 3986 percent-encoding (unreserved characters kept).
inline std::string url_encode(std::string_view s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out.push_back(static_cast<char>(c));
        else { out.push_back('%'); out.push_back(hex[c >> 4]); out.push_back(hex[c & 15]); }
    }
    return out;
}

// For presentation only: never replace Plex identities or media source paths.
inline bool looks_like_media_filename(std::string_view text) {
    if(text.empty())return false;
    if(text.front()=='/'||text.front()=='\\'||(text.size()>2&&text[1]==':'&&(text[2]=='/'||text[2]=='\\')))return true;
    const auto pos=text.rfind('.');if(pos==std::string_view::npos)return false;
    std::string ext(text.substr(pos));std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
    for(auto suffix:{".mkv",".mp4",".m4v",".avi",".mov",".wmv",".ts",".m2ts",".webm",".mpg",".mpeg",".srt",".ass",".ssa",".vtt",".sup",".sub",".idx",".smi",".aac",".ac3",".eac3",".dts",".flac",".m4a",".mp3"})if(ext==suffix)return true;
    return false;
}

using Params = std::vector<std::pair<std::string, std::string>>;

// Appends ?k=v&k=v (or &... if base already has a query). Keys and values are encoded.
inline std::string with_query(std::string base, const Params& q) {
    char sep = base.find('?') == std::string::npos ? '?' : '&';
    for (const auto& [k, v] : q) { base += sep; base += url_encode(k); base += '='; base += url_encode(v); sep = '&'; }
    return base;
}

// 65432 ms -> "1:05", 3725000 ms -> "1:02:05"
inline std::string format_clock(int64_t ms) {
    if (ms < 0) ms = 0;
    const int64_t s = ms / 1000, h = s / 3600, m = (s / 60) % 60, sec = s % 60;
    char b[32];
    if (h > 0) std::snprintf(b, sizeof b, "%lld:%02lld:%02lld", (long long)h, (long long)m, (long long)sec);
    else std::snprintf(b, sizeof b, "%lld:%02lld", (long long)m, (long long)sec);
    return b;
}

// Local wall-clock "HH:MM" for an epoch-seconds timestamp.
inline std::string format_hhmm(int64_t epoch) {
    const std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm{};
    platform::local_time(&t, &tm);
    char b[16];
    std::strftime(b, sizeof b, "%H:%M", &tm);
    return b;
}

// 2147483648 -> "2.0 GB"
inline std::string format_bytes(int64_t b) {
    char buf[32];
    if (b >= (int64_t(1) << 30)) std::snprintf(buf, sizeof buf, "%.1f GB", static_cast<double>(b) / (1 << 30));
    else if (b >= (1 << 20)) std::snprintf(buf, sizeof buf, "%.0f MB", static_cast<double>(b) / (1 << 20));
    else std::snprintf(buf, sizeof buf, "%lld KB", static_cast<long long>(b / 1024));
    return buf;
}

// "Sun 15 Nov" in local time.
inline std::string format_day(int64_t epoch) {
    const std::time_t t = static_cast<std::time_t>(epoch);
    std::tm tm{};
    platform::local_time(&t, &tm);
    char b[32];
    std::strftime(b, sizeof b, "%a %d %b", &tm);
    return b;
}

// "Today" / "Tomorrow" / "Mon 17 Nov", relative to `now`.
inline std::string day_label(int64_t epoch, int64_t now) {
    auto day = [](int64_t e) { std::time_t t = static_cast<std::time_t>(e); std::tm tm{}; platform::local_time(&t, &tm); return tm.tm_year * 400 + tm.tm_yday; };
    const int d = day(epoch) - day(now);
    if (d == 0) return "Today";
    if (d == 1) return "Tomorrow";
    return format_day(epoch);
}

}  // namespace util
