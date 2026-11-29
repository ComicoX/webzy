#include "platform/webos/update_install.h"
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
namespace platform::webos {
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
R stage_package(const app::UpdatePackage& package,Stage& stage){
    char tmpl[]="/media/developer/temp/webzy-update-XXXXXX";
    if(!mkdtemp(tmpl))return R::fail("Cannot create private update staging directory");
    stage.dir=tmpl;stage.file=stage.dir+"/webzy.ipk";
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
R request_install(Stage& stage){
    constexpr char command[]="/usr/bin/luna-send";
    if(access(command,X_OK)!=0)return R::fail("TV installer client unavailable; use the normal IPK installer");
    auto args=util::Json::object();args.set("id",util::Json::string(std::string(app::kUpdateAppId)));args.set("ipkUrl",util::Json::string(stage.file));args.set("subscribe",util::Json::boolean(true));
    auto json=args.dump();
    // Use the normal service call, no root elevation or service identity spoofing. The service
    // can terminate this application while installing. Never delete a package after handoff.
    int fd[2];if(pipe(fd)!=0)return R::fail("Cannot open installer response pipe");
    posix_spawn_file_actions_t actions;
    if(posix_spawn_file_actions_init(&actions)!=0){close(fd[0]);close(fd[1]);return R::fail("Cannot initialize installer process");}
    int rc=posix_spawn_file_actions_adddup2(&actions,fd[1],STDOUT_FILENO);
    if(!rc)rc=posix_spawn_file_actions_addclose(&actions,fd[0]);
    if(!rc)rc=posix_spawn_file_actions_addclose(&actions,fd[1]);
    char* argv[]={const_cast<char*>(command),const_cast<char*>("-n"),const_cast<char*>("1"),const_cast<char*>("-w"),const_cast<char*>("15000"),const_cast<char*>("luna://com.webos.appInstallService/dev/install"),json.data(),nullptr};
    pid_t pid=-1;if(!rc)rc=posix_spawn(&pid,command,&actions,nullptr,argv,environ);
    posix_spawn_file_actions_destroy(&actions);close(fd[1]);
    if(rc!=0){close(fd[0]);return R::fail("Cannot launch TV installer");}
    // Once the installer has been contacted, retain the stage unless an explicit refusal is
    // received: the OS may still be reading the package even if the reply is lost.
    stage.retain=true;
    std::string response;auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    while(response.size()<32768&&std::chrono::steady_clock::now()<deadline){
        pollfd p{fd[0],POLLIN,0};auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
        if(ms<=0)break;
        int n=poll(&p,1,int(ms));if(n<0&&errno==EINTR)continue;if(n<=0)break;
        char buf[2048];auto got=read(fd[0],buf,sizeof(buf));if(got<0&&errno==EINTR)continue;if(got<=0)break;response.append(buf,size_t(got));
    }
    close(fd[0]);int status=0;auto reaped=waitpid(pid,&status,WNOHANG);if(reaped==0){kill(pid,SIGTERM);for(int i=0;i<20&&reaped==0;++i){usleep(10000);reaped=waitpid(pid,&status,WNOHANG);}if(reaped==0){kill(pid,SIGKILL);while(waitpid(pid,&status,0)<0&&errno==EINTR){}}}
    // luna-send -n 1 emits one JSON response; trim possible trailing whitespace via parser.
    auto reply=util::parse_json(response);
    if(reply&&reply->get("returnValue").is_bool()&&!reply->get("returnValue").as_bool()){
        stage.retain=false;return R::fail("TV installer refused the request. Install the release IPK manually.");
    }
    if(reply&&reply->get("returnValue").as_bool()){
        WLOG_I("Update handed to TV installer; staged package %s",stage.file.c_str());return R::ok(true);
    }
    WLOG_W("Installer response unknown; retained verified package at %s",stage.file.c_str());
    return R::ok(false); // handoff status unknown: block further requests in this app process
}
}
util::Result<bool> install_update(const app::UpdatePackage& package){
    // The core has already verified manifest identity and constructed the trusted release URL.
    if(!package.url.starts_with("https://github.com/")||package.sha256.size()!=64)return R::fail("Invalid update package");
    Stage stage;auto result=stage_package(package,stage);if(!result)return result;
    return request_install(stage);
}
}
