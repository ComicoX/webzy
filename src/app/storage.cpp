#include "app/storage.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>

namespace fs = std::filesystem;

namespace app {

std::string FileStorage::default_dir() {
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x) return std::string(x) + "/webzy";
    if (const char* h = std::getenv("HOME"); h && *h) return std::string(h) + "/.config/webzy";
    return "./webzy-config";
}

std::optional<std::string> FileStorage::read(const std::string& name) {
    std::ifstream f(fs::path(dir_) / name, std::ios::binary);
    if (!f) return std::nullopt;
    std::stringstream ss; ss << f.rdbuf();
    return ss.str();
}

bool FileStorage::write(const std::string& name, const std::string& data) {
    std::error_code ec;
    fs::create_directories(dir_, ec);
    fs::permissions(dir_, fs::perms::owner_all, fs::perm_options::replace, ec);
    const fs::path target = fs::path(dir_) / name, tmp = fs::path(dir_) / (name + ".tmp");
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f << data;
        if (!f) return false;
    }
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    fs::rename(tmp, target, ec);  // atomic replace
    return !ec;
}

std::optional<std::string> FileStorage::take(const std::string& name,size_t limit) {
    std::error_code ec;const auto path=fs::path(dir_)/name, claimed=fs::path(dir_)/(name+".reading");
    fs::rename(path,claimed,ec);if(ec)return std::nullopt;
    std::string data;const int fd=::open(claimed.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd>=0){
        struct stat st{};
        if(::fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_size>=0&&static_cast<uintmax_t>(st.st_size)<=limit){
            char b[1024];while(data.size()<=limit){auto n=::read(fd,b,sizeof(b));if(n<0&&errno==EINTR)continue;if(n<0){data.clear();break;}if(n==0)break;data.append(b,size_t(n));}
            if(data.size()>limit)data.clear();
        }
        ::close(fd);
    }
    fs::remove(claimed,ec);return data;
}
bool FileStorage::reset_app_data() {
    // Do not remove the directory, instance lock/socket, or unrelated files.
    constexpr const char* names[]={"auth.json","emby-auth.json","settings.json","profile-settings.json",
        "library-preferences.json","preferred-versions.json","channel-favorites.json","last-live-channel.json",
        "glasshouse-home.json","glasshouse-status.json","glasshouse-command.json","party-relay"};
    bool ok=true;
    for (const auto* name:names) for (const auto* suffix:{"",".tmp",".reading"}) {
        std::error_code ec;
        fs::remove(fs::path(dir_)/(std::string(name)+suffix),ec);
        if(ec)ok=false;
    }
    return ok;
}
void FileStorage::remove(const std::string& name) {
    std::error_code ec;
    fs::remove(fs::path(dir_) / name, ec);
}

}  // namespace app
