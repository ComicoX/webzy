// Exercise actual variadic formatting, not only compiler acceptance.
#include "check.h"
#include "util/log.h"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

void run_log_tests() {
    const auto dir = std::filesystem::temp_directory_path() /
        ("webzy-log-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code ec;
    if (!std::filesystem::create_directory(dir, ec)) {
        CHECK(false, "logger test creates private temporary directory");
        return;
    }
    const auto path = dir / "test.log";
    const auto size = std::numeric_limits<std::size_t>::max();
    util::log_init(path.string());
    WLOG_I("format probe: %zu items, %d trailers, %s", size, 7, "On");
    WLOG_I("signed probe: %td, %lld", std::ptrdiff_t{-17}, 4294967297LL);
    WLOG_I("redaction probe: %zu X-Plex-Token=%s", std::size_t{3}, "test-secret");
    util::log_init("");  // Close the file before reading or removing it on Windows.
    std::ifstream input(path);
    std::ostringstream contents;
    contents << input.rdbuf();
    input.close();
    const auto log = contents.str();
    CHECK(log.find("format probe: " + std::to_string(size) + " items, 7 trailers, On") != std::string::npos,
          "logger preserves full size_t and following mixed arguments");
    CHECK(log.find("signed probe: -17, 4294967297") != std::string::npos,
          "logger preserves ptrdiff_t and long long");
    CHECK(log.find("redaction probe: 3 X-Plex-Token=***") != std::string::npos &&
          log.find("test-secret") == std::string::npos, "logger redacts after variadic formatting");
    std::filesystem::remove_all(dir, ec);
    CHECK(!ec, "logger test removes temporary directory");
}
