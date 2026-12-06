// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
namespace platform::webos {
inline bool private_config_directory(const std::filesystem::path& path){
    struct stat s{};
    return lstat(path.c_str(),&s)==0&&S_ISDIR(s.st_mode)&&s.st_uid==geteuid()&&
        (s.st_mode&0777)==0700&&access(path.c_str(),R_OK|W_OK|X_OK)==0;
}
// Never alter ownership/modes or follow a symlink at the private directory.
inline bool prepare_config(const std::filesystem::path& target){
    if(private_config_directory(target))return true;
    struct stat st{};
    if(lstat(target.c_str(),&st)==0||errno!=ENOENT)return false;
    std::error_code ec;
    if(!target.parent_path().empty())std::filesystem::create_directories(target.parent_path(),ec);
    if(ec)return false;
    if(mkdir(target.c_str(),0700)!=0&&errno!=EEXIST)return false;
    return private_config_directory(target);
}
}
