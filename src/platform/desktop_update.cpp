#include "platform/desktop_update.h"
#include "platform/update_download.h"
#include <filesystem>
#include "util/json.h"
#include "util/log.h"
#include <curl/curl.h>
#include <openssl/evp.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <chrono>
#include <memory>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
namespace platform::desktop {
namespace {
using R=util::Result<bool>;
constexpr size_t max_package=128u*1024u*1024u;
struct Stage {
    std::string dir,file;
    bool retain=false;
    ~Stage(){if(!retain&&!dir.empty()){unlink(file.c_str());rmdir(dir.c_str());}}
};
R stage_package(const app::UpdatePackage& package,Stage& stage,const std::string& target){
    auto tmpl=target+".update-XXXXXX";
    if(!mkdtemp(tmpl.data()))return R::fail("Cannot create private update staging directory");
    stage.dir=tmpl;stage.file=stage.dir+"/webzy";
    return platform::download_update(package,stage.file,max_package);
}
}
namespace {
std::string managed_path(){
    if(getuid()==0||geteuid()!=getuid())return {};
    std::error_code ec;
    auto actual=std::filesystem::read_symlink("/proc/self/exe",ec);if(ec||!actual.is_absolute())return {};
    struct stat st{},dir{};
    if(lstat(actual.c_str(),&st)||!S_ISREG(st.st_mode)||st.st_uid!=getuid()||(st.st_mode&(S_ISUID|S_ISGID|0022))||
       stat(actual.parent_path().c_str(),&dir)||dir.st_uid!=getuid()||(dir.st_mode&0022)||access(actual.parent_path().c_str(),W_OK|X_OK))return {};
    return actual.string();
}
}
std::string update_target(){return managed_path();}
bool managed_install(){return !managed_path().empty();}
util::Result<bool> install_update(const app::UpdatePackage& package){
    auto target=managed_path();if(target.empty())return R::fail("Cannot safely replace the running executable: check file ownership and directory write permissions");
    if(!package.url.starts_with("https://github.com/ComicoX/webzy/releases/download/")||!(package.url.ends_with("/webzy-linux-x86_64")||package.url.ends_with("/webzy-"+package.version+"-linux-x86_64"))||package.sha256.size()!=64)return R::fail("Invalid desktop update package");
    Stage stage;auto result=stage_package(package,stage,target);if(!result)return result;
    // Test the verified executable's version and dynamic-loader compatibility without opening the UI.
    if(chmod(stage.file.c_str(),0700))return R::fail("Cannot make verified update executable");
    char* argv[]={stage.file.data(),const_cast<char*>("--verify-update-version"),const_cast<char*>(package.version.c_str()),nullptr};
    pid_t pid=-1;if(posix_spawn(&pid,stage.file.c_str(),nullptr,nullptr,argv,environ)!=0)return R::fail("Update cannot run on this system; existing installation preserved");
    int status=0;pid_t done=0;auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    while(std::chrono::steady_clock::now()<deadline){done=waitpid(pid,&status,WNOHANG);if(done==pid)break;if(done<0&&errno!=EINTR)break;usleep(20000);}
    if(done!=pid){if(done==0||(done<0&&errno==EINTR)){kill(pid,SIGKILL);while(waitpid(pid,&status,0)<0&&errno==EINTR){}}return R::fail("Update compatibility check did not complete; existing installation preserved");}
    if(!WIFEXITED(status)||WEXITSTATUS(status)!=0)return R::fail("Update is incompatible or has the wrong version; existing installation preserved");
    // Replace only after verification, on the same filesystem. Running process keeps its old inode.
    if(chmod(stage.file.c_str(),0755)||managed_path()!=target||rename(stage.file.c_str(),target.c_str()))return R::fail("Cannot replace desktop executable; existing installation preserved");
    return R::ok(true);
}
}
