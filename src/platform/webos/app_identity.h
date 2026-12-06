// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <string_view>
#include <string>
namespace platform::webos {
inline constexpr std::string_view current_app_id="io.github.comicox.webzy";
inline std::filesystem::path config_path(const std::filesystem::path& base){
    return base/(std::string(current_app_id)+"-config");
}
}
