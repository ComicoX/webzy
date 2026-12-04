// Minimal thread-safe logger: stderr + a file (rotated once per start). Account tokens and
// PINs are redacted from anything logged, so log files can be shared for debugging.
#pragma once
#include <cstdio>
#include <string>

namespace util {

enum class LogLevel { Debug, Info, Warn, Error };

// path empty = stderr only. The previous log is kept as <path>.1.
void log_init(const std::string& path);
bool log_clear();
void log_set_level(LogLevel min);  // default Info; WEBZY_LOG_LEVEL=debug in the desktop app
// Match the CRT format dialect: MinGW GCC's bare printf attribute may select
// legacy MSVCRT rules even when UCRT vsnprintf supports C99 formats (%zu).
// MinGW's stdio headers choose gnu_printf for UCRT GCC and printf for Clang.
#if defined(__MINGW_PRINTF_FORMAT)
void logf(LogLevel level, const char* fmt, ...) __attribute__((format(__MINGW_PRINTF_FORMAT, 2, 3)));
#else
void logf(LogLevel level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
#endif
std::string redact_secrets(std::string s);  // X-Plex-Token=..., pin=..., authToken":"..."

}  // namespace util

#define WLOG_D(...) ::util::logf(::util::LogLevel::Debug, __VA_ARGS__)
#define WLOG_I(...) ::util::logf(::util::LogLevel::Info, __VA_ARGS__)
#define WLOG_W(...) ::util::logf(::util::LogLevel::Warn, __VA_ARGS__)
#define WLOG_E(...) ::util::logf(::util::LogLevel::Error, __VA_ARGS__)
