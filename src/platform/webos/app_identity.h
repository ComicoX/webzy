// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <string_view>
#include <string>
namespace platform::webos {
inline constexpr std::string_view current_app_id="io.github.comicox.webzy";
inline constexpr std::string_view legacy_app_id="dev.webzy.app";
inline std::string_view app_id_for_directory(const std::filesystem::path& directory){
    const auto name=directory.filename().empty()?directory.parent_path().filename():directory.filename();
    return name==legacy_app_id?legacy_app_id:current_app_id;
}
inline std::string_view installed_app_id(){
    std::error_code ec;
    auto exe=std::filesystem::read_symlink("/proc/self/exe",ec);
    return ec?current_app_id:app_id_for_directory(exe.parent_path());
}
inline std::filesystem::path config_path(const std::filesystem::path& base,std::string_view id){
    return base/(std::string(id)+"-config");
}
}
