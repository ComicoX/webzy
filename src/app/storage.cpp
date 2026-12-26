#include "app/storage.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <cerrno>

namespace fs = std::filesystem;

namespace app {

std::string FileStorage::default_dir() {
#ifdef _WIN32
    if (const char* x=std::getenv("LOCALAPPDATA");x&&*x)return std::string(x)+"/Webzy";
    if (const char* x=std::getenv("APPDATA");x&&*x)return std::string(x)+"/Webzy";
#endif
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
        // Buffered writes can fail only at close (for example on a full disk).
        // Keep the previous settings intact if flushing the replacement fails.
        f.close();
        if (!f) {
            fs::remove(tmp, ec);
            return false;
        }
    }
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
#ifdef _WIN32
    return MoveFileExW(tmp.c_str(),target.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
#else
    fs::rename(tmp, target, ec);  // atomic replace
    return !ec;
#endif
}

std::optional<std::string> FileStorage::take(const std::string& name,size_t limit) {
    std::error_code ec;const auto path=fs::path(dir_)/name, claimed=fs::path(dir_)/(name+".reading");
    fs::rename(path,claimed,ec);if(ec)return std::nullopt;
    std::string data;
#ifdef _WIN32
    HANDLE fd=CreateFileW(claimed.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if(fd!=INVALID_HANDLE_VALUE){
        BY_HANDLE_FILE_INFORMATION info{};LARGE_INTEGER size{};
        if(GetFileType(fd)==FILE_TYPE_DISK&&GetFileInformationByHandle(fd,&info)&&!(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))&&GetFileSizeEx(fd,&size)&&size.QuadPart>=0&&static_cast<uint64_t>(size.QuadPart)<=limit){
            char b[1024];DWORD n=0;while(data.size()<=limit){if(!ReadFile(fd,b,sizeof b,&n,nullptr)){data.clear();break;}if(!n)break;data.append(b,n);}if(data.size()>limit)data.clear();
        }
        CloseHandle(fd);
    }
#else
    const int fd=::open(claimed.c_str(),O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd>=0){
        struct stat st{};
        if(::fstat(fd,&st)==0&&S_ISREG(st.st_mode)&&st.st_size>=0&&static_cast<uintmax_t>(st.st_size)<=limit){
            char b[1024];while(data.size()<=limit){auto n=::read(fd,b,sizeof(b));if(n<0&&errno==EINTR)continue;if(n<0){data.clear();break;}if(n==0)break;data.append(b,size_t(n));}
            if(data.size()>limit)data.clear();
        }
        ::close(fd);
    }
#endif
    fs::remove(claimed,ec);return data;
}
bool FileStorage::reset_app_data() {
    // Do not remove the directory, instance lock/socket, or unrelated files.
    constexpr const char* names[]={"auth.json","emby-auth.json","settings.json","profile-settings.json",
        "playback-bookmarks.json","library-preferences.json","preferred-versions.json","preferred-providers.json","server-quality.json","progress-sync.json","emby-playback-choices.json","channel-favorites.json","last-live-channel.json",
        "arr-integrations.json","glasshouse-home.json","glasshouse-status.json","glasshouse-command.json","party-relay"};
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
