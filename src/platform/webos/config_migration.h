// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "platform/webos/app_identity.h"
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstdio>
#include <cstdint>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
namespace platform::webos {
// No transient mailbox, artwork, helper status, or pending privileged request is migrated.
inline constexpr const char* migration_files[]={"auth.json","emby-auth.json","settings.json","profile-settings.json",
    "library-preferences.json","preferred-versions.json","preferred-providers.json","server-quality.json",
    "progress-sync.json","emby-playback-choices.json","channel-favorites.json","last-live-channel.json","party-relay"};
inline bool private_config_directory(const std::filesystem::path& path){
    struct stat s{};
    return lstat(path.c_str(),&s)==0&&S_ISDIR(s.st_mode)&&s.st_uid==geteuid()&&
        (s.st_mode&0777)==0700&&access(path.c_str(),R_OK|W_OK|X_OK)==0;
}
namespace migration_detail {
struct Fd {int fd;~Fd(){if(fd>=0)close(fd);} Fd(const Fd&)=delete;Fd& operator=(const Fd&)=delete;explicit Fd(int value):fd(value){}};
inline bool write_all(int fd,const char* data,size_t n){
    while(n){auto w=write(fd,data,n);if(w<0&&errno==EINTR)continue;if(w<=0)return false;data+=w;n-=static_cast<size_t>(w);}return true;
}
inline bool copy_file(int from,int to,const char* name){
    Fd in(openat(from,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC));
    if(in.fd<0)return errno==ENOENT;
    struct stat s{};
    constexpr size_t limit=16u*1024u*1024u;
    if(fstat(in.fd,&s)!=0||!S_ISREG(s.st_mode)||s.st_uid!=geteuid()||s.st_nlink!=1||(s.st_mode&0077)||s.st_size<0||static_cast<uintmax_t>(s.st_size)>limit)return false;
    Fd out(openat(to,name,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));
    if(out.fd<0)return false;
    std::array<char,16384> buf{};size_t total=0;
    for(;;){auto n=read(in.fd,buf.data(),buf.size());if(n<0&&errno==EINTR)continue;if(n<0)return false;if(n==0)break;
        total+=static_cast<size_t>(n);if(total>limit||!write_all(out.fd,buf.data(),static_cast<size_t>(n)))return false;}
    return fsync(out.fd)==0;
}
inline bool marker(int to){Fd fd(openat(to,"package-migration-pending",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600));return fd.fd>=0&&write_all(fd.fd,"1",1)&&fsync(fd.fd)==0;}
}
enum class ConfigPreparation {Ready, Imported, LegacyUnavailable, Failed};
// Import only into an absent destination. A failed or inaccessible legacy import
// must not prevent a fresh new-ID start, and never modifies the legacy directory.
inline ConfigPreparation prepare_config(const std::filesystem::path& target,const std::filesystem::path& legacy={}){
    namespace fs=std::filesystem;
    using namespace migration_detail;
    if(private_config_directory(target))return ConfigPreparation::Ready;
    struct stat st{};
    if(lstat(target.c_str(),&st)==0||errno!=ENOENT)return ConfigPreparation::Failed;
    std::error_code ec;
    fs::create_directories(target.parent_path(),ec);
    if(ec)return ConfigPreparation::Failed;
    bool old_exists=false;
    if(!legacy.empty()){old_exists=lstat(legacy.c_str(),&st)==0||errno!=ENOENT;}
    if(old_exists&&private_config_directory(legacy)){
        auto pattern=(target.string()+".import-XXXXXX");
        if(mkdtemp(pattern.data())){
            Fd from(open(legacy.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
            Fd to(open(pattern.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));
            struct stat owner{};
            bool ok=from.fd>=0&&to.fd>=0&&fstat(from.fd,&owner)==0&&owner.st_uid==geteuid()&&(owner.st_mode&0777)==0700;
            if(ok)for(const auto* name:migration_files)if(!copy_file(from.fd,to.fd,name)){ok=false;break;}
            if(ok&&marker(to.fd)&&fsync(to.fd)==0&&rename(pattern.c_str(),target.c_str())==0)return ConfigPreparation::Imported;
            fs::remove_all(pattern,ec);
        }
    }
    if(mkdir(target.c_str(),0700)!=0)return private_config_directory(target)?ConfigPreparation::Ready:ConfigPreparation::Failed;
    if(!private_config_directory(target))return ConfigPreparation::Failed;
    if(old_exists){Fd to(open(target.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));if(to.fd>=0) (void)marker(to.fd);return ConfigPreparation::LegacyUnavailable;}
    return ConfigPreparation::Ready;
}
}
