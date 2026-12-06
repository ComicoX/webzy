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
    const auto close_file = [](FILE* f) { fclose(f); };
    std::unique_ptr<FILE,decltype(close_file)> file(fopen(stage.file.c_str(),"wb"),close_file);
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
// The installer may terminate Webzy. A detached, unprivileged helper owns the
// subscription and requests relaunch only after terminal success and version checks.
R request_install(Stage& stage,const std::string& version){
    const char* command=access("/usr/bin/luna-send-pub",X_OK)==0?"/usr/bin/luna-send-pub":"/usr/bin/luna-send";
    if(access(command,X_OK)!=0||access("/bin/sh",X_OK)!=0)return R::fail("TV installer client unavailable; use the normal IPK installer");
    char exe[4096];auto len=readlink("/proc/self/exe",exe,sizeof(exe)-1);
    if(len<=0||len>=static_cast<ssize_t>(sizeof(exe)-1))return R::fail("Cannot locate installed TV application");
    exe[len]='\0';std::string app_path(exe);
    const bool migration=app_path.ends_with("/dev.webzy.app/webzy");
    if(!migration&&!app_path.ends_with("/io.github.comicox.webzy/webzy"))return R::fail("Not an installed TV application");
    const std::string source_id=migration?"dev.webzy.app":std::string(app::kUpdateAppId);
    if(migration)app_path.replace(app_path.size()-std::string("dev.webzy.app/webzy").size(),std::string("dev.webzy.app/webzy").size(),std::string(app::kUpdateAppId)+"/webzy");
    auto close_request=util::Json::object();close_request.set("id",util::Json::string(source_id));const auto close_json=close_request.dump();
    auto args=util::Json::object();args.set("id",util::Json::string(std::string(app::kUpdateAppId)));args.set("ipkUrl",util::Json::string(stage.file));args.set("subscribe",util::Json::boolean(true));
    auto json=args.dump();auto parent=std::to_string(getpid());
    // No shell interpolation of release values: each is a separate positional argument.
    // Compact Luna JSON is emitted one response per line (no -f). Bound the logs and wait.
    constexpr char helper[]=R"SH(
        dir=$1; request=$2; exe=$3; version=$4; oldpid=$5; luna=$6; close_request=$7; migration=$8
        umask 077
        exec >>"$dir/helper.log" 2>&1
        ulimit -f 256 || exit 1
        # Keep the interactive Luna subscription alive even without an SSH TTY.
        mkfifo "$dir/installer.stdin" || exit 1
        exec 3<>"$dir/installer.stdin"
        rm -f "$dir/installer.stdin"
        "$luna" -i luna://com.webos.appInstallService/dev/install "$request" <&3 >"$dir/installer.log" 2>&1 &
        installer=$!
        trap 'kill "$installer" 2>/dev/null || true' EXIT
        installer_state() {
            # Terminal success is scoped to the main app. Only the exact
            # subscription-disconnected notification AFTER success is benign.
            awk '
            /^[[:space:]]*\{/ && /\}[[:space:]]*$/ {
                if ($0 ~ /"returnValue"[[:space:]]*:[[:space:]]*false/) {
                    if (!(complete && $0 ~ /"methodName"[[:space:]]*:[[:space:]]*"install"/ && $0 ~ /"errorCode"[[:space:]]*:[[:space:]]*-1([,}[:space:]])/ && $0 ~ /"errorText"[[:space:]]*:[[:space:]]*"install has been disconnected[.]"/)) bad=1
                }
                if ($0 ~ /"status"[[:space:]]*:[[:space:]]*"(FAILED|failed)"/ || $0 ~ /"state"[[:space:]]*:[[:space:]]*"(failed|install failed|installation failed)"/) bad=1
                if ($0 ~ /"id"[[:space:]]*:[[:space:]]*"io[.]github[.]comicox[.]webzy"/ && $0 ~ /"statusValue"[[:space:]]*:[[:space:]]*30([,}[:space:]])/ && $0 ~ /"state"[[:space:]]*:[[:space:]]*"installed"/) complete=1
            }
            END { if (bad) print "failed"; else if (complete) print "installed"; else print "pending" }
            ' "$1"
        }
        i=0
        while [ "$i" -lt 120 ]; do
            state=$(installer_state "$dir/installer.log") || exit 1
            if [ "$state" = failed ]; then echo 'Installer refused or failed'; exit 1; fi
            if [ "$state" = installed ]; then
                # Older official binaries predate the build ID. Accept their numeric
                # marker only when no build-ID marker exists at all.
                verified=0
                if [ -x "$exe" ] && { grep -aqF "WEBZY_BUILD_ID=$version;" "$exe" ||
                   { ! grep -aqF 'WEBZY_BUILD_ID=' "$exe" && grep -aqF "WEBZY_BUILD_VERSION=$version" "$exe"; }; } &&
                   [ "$(sed -n 's/.*"version"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "${exe%/*}/appinfo.json")" = "$version" ] &&
                   [ "$(sed -n 's/.*"id"[[:space:]]*:[[:space:]]*"\([^"]*\)".*/\1/p' "${exe%/*}/appinfo.json")" = io.github.comicox.webzy ]; then
                    verified=1
                fi
                if [ "$migration" = 1 ] && { [ ! -r "$exe" ] || [ ! -r "${exe%/*}/appinfo.json" ]; }; then
                    echo 'Cross-ID installed files are not visible; requesting launch after verified download and terminal installer success only'
                    verified=1
                fi
                if [ "$verified" = 1 ]; then
                    kill "$installer" 2>/dev/null || true
                    if [ "$migration" = 1 ]; then
                        # Cross-ID install must not close the working legacy app first.
                        # SAM acknowledgement is NOT evidence that the new app started.
                        "$luna" -n 1 -w 10000 luna://com.webos.applicationManager/launch '{"id":"io.github.comicox.webzy"}' >"$dir/launch.log" 2>&1
                        rm -f "$dir/webzy.ipk"
                        if grep -Eq '"returnValue"[[:space:]]*:[[:space:]]*true' "$dir/launch.log"; then
                            echo 'New application launch requested; verify its UI and playback before removing the legacy app'; exit 0
                        fi
                        echo 'New application launch was not acknowledged; legacy application retained'; exit 1
                    fi
                    if kill -0 "$oldpid" 2>/dev/null; then
                        "$luna" -n 1 -w 10000 luna://com.webos.applicationManager/closeByAppId "$close_request" || exit 1
                    fi
                    j=0; while kill -0 "$oldpid" 2>/dev/null && [ "$j" -lt 15 ]; do sleep 1; j=$((j+1)); done
                    if kill -0 "$oldpid" 2>/dev/null; then echo 'Old application still running'; exit 1; fi
                    "$luna" -n 1 -w 10000 luna://com.webos.applicationManager/launch '{"id":"io.github.comicox.webzy"}' >"$dir/launch.log" 2>&1
                    if grep -Eq '"returnValue"[[:space:]]*:[[:space:]]*true' "$dir/launch.log"; then
                        rm -f "$dir/webzy.ipk" "$dir/installer.log" "$dir/launch.log" "$dir/helper.log"; rmdir "$dir"; exit 0
                    fi
                    echo 'Installed, but launch was not acknowledged'; exit 1
                fi
            fi
            if ! kill -0 "$installer" 2>/dev/null; then echo 'Installer ended without verified completion'; exit 1; fi
            sleep 1; i=$((i+1))
        done
        echo 'Installation completion not verified; retained package and logs'; exit 1
    )SH";
    // Fork only to establish a detached session; immediately exec in the child.
    // All argument storage is prepared before fork in this multithreaded app.
    const char* argv[]={"sh","-c",helper,"webzy-update",stage.dir.c_str(),json.c_str(),app_path.c_str(),version.c_str(),parent.c_str(),command,close_json.c_str(),migration?"1":"0",nullptr};
    pid_t pid=fork();if(pid<0)return R::fail("Cannot start TV update helper");
    if(pid==0){if(setsid()<0)_exit(125);pid_t child=fork();if(child<0)_exit(125);if(child>0)_exit(0);execv("/bin/sh",const_cast<char* const*>(argv));_exit(127);}
    int status=0;pid_t reaped;do{reaped=waitpid(pid,&status,0);}while(reaped<0&&errno==EINTR);
    stage.retain=true;
    if(reaped!=pid||!WIFEXITED(status)||WEXITSTATUS(status)!=0)return R::ok(false);
    WLOG_I("TV update helper started; logs in %s",stage.dir.c_str());return R::ok(true);
}
}
util::Result<bool> install_update(const app::UpdatePackage& package){
    // The core has already verified manifest identity and constructed the trusted release URL.
    if(!package.url.starts_with("https://github.com/ComicoX/webzy/releases/download/")||package.sha256.size()!=64)return R::fail("Invalid update package");
    Stage stage;auto result=stage_package(package,stage);if(!result)return result;
    return request_install(stage,package.version);
}
}
