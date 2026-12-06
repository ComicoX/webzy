// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "util/json.h"
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#include <functional>
#include <string>
namespace platform::webos {
struct MediaCapabilities {
    enum class Support { Unknown, No, Yes };
    Support hdr=Support::Unknown, vision=Support::Unknown, atmos=Support::Unknown;
    static Support flag(const util::Json& j){return !j.is_bool()?Support::Unknown:j.as_bool()?Support::Yes:Support::No;}
    static MediaCapabilities parse(const std::string& response){
        auto j=util::parse_json(response);
        if(!j||!j->get("returnValue").as_bool())return {};
        const auto& c=j->get("configs");
        return {flag(c.get("tv.model.supportHDR")),flag(c.get("tv.config.supportDolbyHDRContents")),flag(c.get("tv.config.supportDolbyTVATMOS"))};
    }
    static const char* label(Support s){return s==Support::Yes?"Supported":s==Support::No?"Not supported":"Unknown";}
};
// Read-only LG configd request; no impersonation, shell, system changes or privilege escalation.
// Called on the playback worker. Missing/denied/timeout is unknown, never affirmative.
inline MediaCapabilities query_media_capabilities(const std::function<bool()>& cancelled){
    using Clock=std::chrono::steady_clock;
    const char* client=access("/usr/bin/luna-send-pub",X_OK)==0?"/usr/bin/luna-send-pub":"/usr/bin/luna-send";
    if(access(client,X_OK)!=0||cancelled())return {};
    int fd[2];if(pipe(fd)!=0)return {};
    const int flags=fcntl(fd[0],F_GETFL);
    if(flags<0||fcntl(fd[0],F_SETFL,flags|O_NONBLOCK)<0){close(fd[0]);close(fd[1]);return {};}
    (void)fcntl(fd[0],F_SETFD,FD_CLOEXEC);(void)fcntl(fd[1],F_SETFD,FD_CLOEXEC);
    const pid_t child=fork();
    if(child==0){
        close(fd[0]);if(dup2(fd[1],STDOUT_FILENO)<0)_exit(126);close(fd[1]);
        execl(client,client,"-n","1","luna://com.webos.service.config/getConfigs",R"({"configNames":["tv.model.supportHDR","tv.config.supportDolbyHDRContents","tv.config.supportDolbyTVATMOS"]})",static_cast<char*>(nullptr));
        _exit(127);
    }
    close(fd[1]);if(child<0){close(fd[0]);return {};}
    const auto deadline=Clock::now()+std::chrono::milliseconds(1500);
    std::string result;bool reaped=false,invalid=false,missing=false;int status=0;
    auto drain=[&]{char buf[1024];for(;;){auto n=read(fd[0],buf,sizeof buf);if(n>0){if(result.size()+static_cast<size_t>(n)>8192){invalid=true;return;}result.append(buf,static_cast<size_t>(n));}else if(n<0&&errno==EINTR)continue;else return;}};
    while(Clock::now()<deadline&&!cancelled()&&!invalid){
        drain();const auto w=waitpid(child,&status,WNOHANG);if(w==child){reaped=true;drain();break;}if(w<0&&errno!=EINTR){missing=true;break;}
        pollfd p{fd[0],POLLIN,0};(void)poll(&p,1,25);
    }
    if(!reaped&&!missing){kill(child,SIGKILL);while(waitpid(child,&status,0)<0&&errno==EINTR){}}
    close(fd[0]);if(!reaped||invalid||!WIFEXITED(status)||WEXITSTATUS(status)!=0||cancelled())return {};
    return MediaCapabilities::parse(result);
}
}
