#include "platform/desktop_update.h"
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
struct Sink { FILE* file; EVP_MD_CTX* hash; size_t size=0; };
size_t write_package(char* data,size_t size,size_t count,void* context){
    auto& sink=*static_cast<Sink*>(context);
    if(size==0||count==0)return 0;
    if(count>(max_package-sink.size)/size)return 0;
    const auto n=size*count;
    if(fwrite(data,1,n,sink.file)!=n||EVP_DigestUpdate(sink.hash,data,n)!=1)return 0;
    sink.size+=n;return n;
}
R stage_package(const app::UpdatePackage& package,Stage& stage,const std::string& target){
    auto tmpl=target+".update-XXXXXX";
    if(!mkdtemp(tmpl.data()))return R::fail("Cannot create private update staging directory");
    stage.dir=tmpl;stage.file=stage.dir+"/webzy";
    std::unique_ptr<FILE,decltype(&fclose)> file(fopen(stage.file.c_str(),"wb"),fclose);
    if(!file||fchmod(fileno(file.get()),0600)!=0)return R::fail("Cannot create update package file");
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> hash(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    if(!hash||EVP_DigestInit_ex(hash.get(),EVP_sha256(),nullptr)!=1)return R::fail("Cannot initialize SHA-256");
    std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> curl(curl_easy_init(),curl_easy_cleanup);
    if(!curl)return R::fail("Cannot initialize package download");
    Sink sink{file.get(),hash.get()};
    auto* h=curl.get();curl_easy_setopt(h,CURLOPT_URL,package.url.c_str());
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(h,CURLOPT_PROTOCOLS_STR,"https");curl_easy_setopt(h,CURLOPT_REDIR_PROTOCOLS_STR,"https");
#else
    curl_easy_setopt(h,CURLOPT_PROTOCOLS,CURLPROTO_HTTPS);curl_easy_setopt(h,CURLOPT_REDIR_PROTOCOLS,CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(h,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYHOST,2L);
    if(const auto* ca=getenv("SSL_CERT_FILE");ca&&*ca)curl_easy_setopt(h,CURLOPT_CAINFO,ca);
    curl_easy_setopt(h,CURLOPT_USERAGENT,"Webzy updater");curl_easy_setopt(h,CURLOPT_FOLLOWLOCATION,1L);curl_easy_setopt(h,CURLOPT_MAXREDIRS,5L);
    curl_easy_setopt(h,CURLOPT_NOSIGNAL,1L);curl_easy_setopt(h,CURLOPT_CONNECTTIMEOUT_MS,10000L);curl_easy_setopt(h,CURLOPT_TIMEOUT_MS,300000L);
    curl_easy_setopt(h,CURLOPT_FAILONERROR,1L);curl_easy_setopt(h,CURLOPT_MAXFILESIZE_LARGE,curl_off_t(max_package));
    curl_easy_setopt(h,CURLOPT_WRITEFUNCTION,write_package);curl_easy_setopt(h,CURLOPT_WRITEDATA,&sink);
    const auto result=curl_easy_perform(h);long status=0;curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&status);
    if(result!=CURLE_OK||status!=200||sink.size==0)return R::fail("Update package download failed or exceeded 128 MiB");
    if(fflush(file.get())||fsync(fileno(file.get())))return R::fail("Cannot write update package");
    std::array<unsigned char,EVP_MAX_MD_SIZE> digest{};unsigned n=0;
    if(EVP_DigestFinal_ex(hash.get(),digest.data(),&n)!=1||n!=32)return R::fail("Cannot calculate package checksum");
    std::string hex;constexpr char digits[]="0123456789abcdef";
    for(unsigned i=0;i<n;++i){hex+=digits[digest[i]>>4];hex+=digits[digest[i]&15];}
    if(hex!=package.sha256)return R::fail("Update package SHA-256 mismatch; not installed");
    return R::ok(true);
}
}
namespace {
std::string managed_path(){
    if(getuid()==0||geteuid()!=getuid())return {};
    const char* home=getenv("HOME");if(!home||!*home)return {};
    std::error_code ec;
    auto actual=std::filesystem::read_symlink("/proc/self/exe",ec);if(ec||!actual.is_absolute())return {};
    auto base=std::filesystem::canonical(home,ec);if(ec)return {};
    auto rel=actual.lexically_relative(base);
    if(rel.empty()||rel.is_absolute()||*rel.begin()=="..")return {};
    // The installed launcher and the official portable release name are supported;
    // don't replace package-manager paths or the source tree's webzy build.
    if(actual!=base/".local/bin/webzy"&&actual.filename()!="webzy-linux-x86_64")return {};
    struct stat st{},dir{};
    if(lstat(actual.c_str(),&st)||!S_ISREG(st.st_mode)||st.st_uid!=getuid()||(st.st_mode&(S_ISUID|S_ISGID|0022))||
       stat(actual.parent_path().c_str(),&dir)||dir.st_uid!=getuid()||(dir.st_mode&0022)||access(actual.parent_path().c_str(),W_OK|X_OK))return {};
    return actual.string();
}
}
std::string update_target(){return managed_path();}
bool managed_install(){return !managed_path().empty();}
util::Result<bool> install_update(const app::UpdatePackage& package){
    auto target=managed_path();if(target.empty())return R::fail("Only user-managed Webzy installations in your home directory can self-update");
    if(!package.url.starts_with("https://github.com/ComicoX/webzy/releases/download/")||!package.url.ends_with("/webzy-linux-x86_64")||package.sha256.size()!=64)return R::fail("Invalid desktop update package");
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
