#pragma once
#ifndef WEBZY_WEBOS
#ifdef _WIN32
#include "platform/windows_instance.h"
#else
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>
#include <unistd.h>
#include <filesystem>
#include <cstring>
#include <cerrno>
#include <chrono>
#include <thread>
namespace platform {
class DesktopInstance {
    int lock_=-1, fd_=-1; bool owner_=false; std::string path_;
public:
    enum class Result { Owner, Activated, Error };
    Result start(const std::string& dir){
        std::error_code ec;std::filesystem::create_directories(dir,ec);if(ec)return Result::Error;
        std::filesystem::permissions(dir,std::filesystem::perms::owner_all,std::filesystem::perm_options::replace,ec);if(ec)return Result::Error;
        path_=dir+"/activate.sock";sockaddr_un addr{};addr.sun_family=AF_UNIX;if(path_.size()>=sizeof(addr.sun_path))return Result::Error;std::memcpy(addr.sun_path,path_.c_str(),path_.size()+1);
        lock_=open((dir+"/instance.lock").c_str(),O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);if(lock_<0)return Result::Error;
        fd_=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);if(fd_<0)return Result::Error;
        if(flock(lock_,LOCK_EX|LOCK_NB)==0){owner_=true;unlink(path_.c_str());return bind(fd_,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==0?Result::Owner:Result::Error;}
        if(errno!=EWOULDBLOCK&&errno!=EAGAIN)return Result::Error;
        for(int i=0;i<40;++i){if(sendto(fd_,"R",1,0,reinterpret_cast<sockaddr*>(&addr),sizeof(addr))==1)return Result::Activated;std::this_thread::sleep_for(std::chrono::milliseconds(25));}
        return Result::Error;
    }
    bool activation_requested(){char b[32];bool found=false;while(recv(fd_,b,sizeof(b),0)>0)found=true;return found;}
    ~DesktopInstance(){if(owner_)unlink(path_.c_str());if(fd_>=0)close(fd_);if(lock_>=0)close(lock_);}
};
}
#endif

#endif
