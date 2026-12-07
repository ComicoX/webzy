// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
namespace platform::webos {
inline bool private_config_directory(const std::filesystem::path& path){
    struct stat s{};
    return lstat(path.c_str(),&s)==0&&S_ISDIR(s.st_mode)&&s.st_uid==geteuid()&&
        (s.st_mode&0777)==0700&&access(path.c_str(),R_OK|W_OK|X_OK)==0;
}
// webOS may reset developer-storage permissions to 0777. Restore the existing
// app-owned directory before opening credentials; never follow a symlink or
// change another owner's directory. Do not copy, reset or migrate its data.
inline bool prepare_config(const std::filesystem::path& target,bool* repaired=nullptr){
    if(repaired)*repaired=false;
    struct stat st{};
    if(lstat(target.c_str(),&st)!=0){
        if(errno!=ENOENT)return false;
        std::error_code ec;
        if(!target.parent_path().empty())std::filesystem::create_directories(target.parent_path(),ec);
        if(ec){errno=ec.value();return false;}
        if(mkdir(target.c_str(),0700)!=0&&errno!=EEXIST)return false;
    }
    const int fd=open(target.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(fd<0)return false;
    const auto finish=[fd](int error){close(fd);errno=error;return error==0;};
    if(fstat(fd,&st)!=0)return finish(errno);
    if(!S_ISDIR(st.st_mode)||st.st_uid!=geteuid())return finish(EACCES);
    const bool needs_repair=(st.st_mode&0777)!=0700;
    if(needs_repair&&fchmod(fd,0700)!=0)return finish(errno);
    if(fstat(fd,&st)!=0)return finish(errno);
    if((st.st_mode&0777)!=0700||st.st_uid!=geteuid())return finish(EACCES);
    struct stat current{};
    if(lstat(target.c_str(),&current)!=0)return finish(errno);
    if(!S_ISDIR(current.st_mode)||current.st_dev!=st.st_dev||current.st_ino!=st.st_ino||
       current.st_uid!=st.st_uid||(current.st_mode&0777)!=0700)return finish(EACCES);
    if(access(target.c_str(),R_OK|W_OK|X_OK)!=0)return finish(errno);
    if(repaired)*repaired=needs_repair;
    return finish(0);
}
}
