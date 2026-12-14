#include "platform/portable.h"
#include "util/log.h"

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>


namespace util {
namespace {
std::mutex g_mu;
FILE* g_file = nullptr;
std::string g_path;
std::atomic<int> g_min{1};  // Info

void redact_param(std::string& s, const std::string& key) {
    size_t pos = 0;
    while ((pos = s.find(key, pos)) != std::string::npos) {
        const size_t v = pos + key.size();
        size_t e = v;
        while (e < s.size() && s[e] != '&' && s[e] != ' ' && s[e] != '"' && s[e] != '\n') ++e;
        s.replace(v, e - v, "***");
        pos = v + 3;
    }
}
}  // namespace

std::string redact_secrets(std::string s) {
    redact_param(s, "X-Plex-Token=");
    redact_param(s, "api_key=");
    redact_param(s, "ApiKey=");
    redact_param(s, "X-Api-Key: ");
    redact_param(s, "X-Api-Key=");
    redact_param(s, "X-Emby-Token=");
    redact_param(s, "X-Emby-Token: ");
    redact_param(s, "pin=");
    redact_param(s, "X-Plex-Token: ");
    redact_param(s, "authToken\":\"");
    return s;
}

void log_set_level(LogLevel min) { g_min = static_cast<int>(min); }

void log_init(const std::string& path) {
    std::lock_guard<std::mutex> l(g_mu);
    if (g_file) { std::fclose(g_file); g_file = nullptr; }
    g_path=path;
    if (path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::filesystem::rename(path, path + ".1", ec);
    g_file = std::fopen(path.c_str(), "w");
}

bool log_clear() {
    std::lock_guard<std::mutex> l(g_mu);
    if(g_path.empty())return true;
    bool ok=true;
    if(g_file){
        if(std::fflush(g_file)!=0||!platform::truncate_file(g_file)||std::fseek(g_file,0,SEEK_SET)!=0)ok=false;
    }else{
        std::error_code ec;std::filesystem::remove(g_path,ec);if(ec)ok=false;
    }
    std::error_code ec;std::filesystem::remove(g_path+".1",ec);
    return ok&&!ec;
}
void logf(LogLevel level, const char* fmt, ...) {
    if (static_cast<int>(level) < g_min.load()) return;
    char body[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(body, sizeof body, fmt, ap);
    va_end(ap);
    const std::string msg = redact_secrets(body);

    using namespace std::chrono;
    const auto now = system_clock::now();
    const std::time_t t = system_clock::to_time_t(now);
    const int ms = static_cast<int>(duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm tm{};
    platform::local_time(&t, &tm);
    char ts[32];
    std::strftime(ts, sizeof ts, "%H:%M:%S", &tm);
    static const char* names[] = {"D", "I", "W", "E"};
    char line[2300];
    std::snprintf(line, sizeof line, "%s.%03d %s %s\n", ts, ms, names[static_cast<int>(level)], msg.c_str());

    std::lock_guard<std::mutex> l(g_mu);
    std::fputs(line, stderr);
    if (g_file) { std::fputs(line, g_file); std::fflush(g_file); }
}

}  // namespace util
