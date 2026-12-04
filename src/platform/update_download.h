#pragma once
#include "app/update.h"
#include <filesystem>
namespace platform {
// Download into a newly created private staging directory. HTTPS only, bounded,
// checked SHA-256, with no executable launch until the digest matches.
util::Result<bool> download_update(const app::UpdatePackage& package,const std::filesystem::path& file,size_t limit);
}
