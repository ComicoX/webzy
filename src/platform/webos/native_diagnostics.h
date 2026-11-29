// Optional local firmware diagnostics. GPL-3.0-or-later.
#pragma once
#include <string>
namespace platform::webos {
// Runs after renderer initialization; uses only packaged synthetic media.
int run_starfish_preflight();
int run_feed_probe(const std::string& path, void* renderer);
}
