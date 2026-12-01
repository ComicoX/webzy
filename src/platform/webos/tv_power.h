#pragma once
#include <chrono>
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include "util/json.h"
#include "util/result.h"

namespace platform::webos {
// LG TV soft power-off (normal remote-like standby, not screen blanking or hard
// shutdown). Firmware/LS2 permissions vary; never impersonate a service or retry
// with elevated privileges. Acknowledgment only confirms the request.
inline util::Result<bool> request_power_off(){
    using R=util::Result<bool>;
    using Clock=std::chrono::steady_clock;
    const char* luna=access("/usr/bin/luna-send",X_OK)==0?"/usr/bin/luna-send":"/usr/bin/luna-send-pub";
    if(access(luna,X_OK)!=0)return R::fail("TV power service client unavailable");
    int fds[2];if(pipe(fds)!=0)return R::fail("Cannot open TV power response pipe");
    const int flags=fcntl(fds[0],F_GETFL);
    if(flags<0||fcntl(fds[0],F_SETFL,flags|O_NONBLOCK)<0){close(fds[0]);close(fds[1]);return R::fail("Cannot configure TV power response pipe");}
    (void)fcntl(fds[0],F_SETFD,FD_CLOEXEC);(void)fcntl(fds[1],F_SETFD,FD_CLOEXEC);
    const pid_t pid=fork();
    if(pid==0){
        close(fds[0]);
        if(dup2(fds[1],STDOUT_FILENO)<0||dup2(fds[1],STDERR_FILENO)<0)_exit(126);
        close(fds[1]);
        execl(luna,luna,"-n","1","luna://com.webos.service.tvpower/power/powerOff","{\"reason\":\"remoteKey\"}",static_cast<char*>(nullptr));
        _exit(127);
    }
    close(fds[1]);
    if(pid<0){close(fds[0]);return R::fail("Cannot request TV power-off");}
    const auto deadline=Clock::now()+std::chrono::seconds(5);
    std::string response;int status=0;bool reaped=false,too_large=false,child_missing=false;
    auto drain=[&]{char buf[1024];for(;;){auto n=read(fds[0],buf,sizeof buf);if(n>0){if(response.size()+static_cast<size_t>(n)>8192){too_large=true;return;}response.append(buf,static_cast<size_t>(n));}else if(n<0&&errno==EINTR)continue;else return;}};
    while(Clock::now()<deadline&&!too_large){
        drain();
        auto w=waitpid(pid,&status,WNOHANG);if(w==pid){reaped=true;drain();break;}if(w<0&&errno!=EINTR){child_missing=true;break;}
        pollfd fd{fds[0],POLLIN,0};(void)poll(&fd,1,50);
    }
    if(!reaped&&!child_missing){kill(pid,SIGKILL);while(waitpid(pid,&status,0)<0&&errno==EINTR){}}
    close(fds[0]);
    if(!reaped||too_large||!WIFEXITED(status)||WEXITSTATUS(status)!=0)return R::fail("TV power-off request not confirmed");
    auto reply=util::parse_json(response);
    if(reply&&reply->get("returnValue").as_bool())return R::ok(true);
    return R::fail("TV power-off rejected or not confirmed");
}
} // namespace platform::webos
