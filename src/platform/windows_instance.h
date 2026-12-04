#pragma once
#include <windows.h>
#include <filesystem>
#include <string>
#include <cstdint>
namespace platform {
class DesktopInstance {
    HANDLE lock_=INVALID_HANDLE_VALUE,event_=nullptr;
public:
    enum class Result { Owner, Activated, Error };
    Result start(const std::string& dir){
        std::error_code ec;std::filesystem::create_directories(dir,ec);if(ec)return Result::Error;
        auto path=std::filesystem::absolute(std::filesystem::path(dir),ec).lexically_normal();if(ec)return Result::Error;
        uint64_t hash=14695981039346656037ull;for(auto c:path.native()){hash^=static_cast<uint64_t>(c);hash*=1099511628211ull;}
        auto name=L"Local\\WebzyActivate-"+std::to_wstring(hash);
        event_=CreateEventW(nullptr,FALSE,FALSE,name.c_str());if(!event_)return Result::Error;
        lock_=CreateFileW((path/L"instance.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_ALWAYS,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(lock_!=INVALID_HANDLE_VALUE)return Result::Owner;
        if(GetLastError()==ERROR_SHARING_VIOLATION&&SetEvent(event_))return Result::Activated;
        return Result::Error;
    }
    bool activation_requested(){return event_&&WaitForSingleObject(event_,0)==WAIT_OBJECT_0;}
    ~DesktopInstance(){if(lock_!=INVALID_HANDLE_VALUE)CloseHandle(lock_);if(event_)CloseHandle(event_);}
    DesktopInstance()=default;
    DesktopInstance(const DesktopInstance&)=delete;
    DesktopInstance& operator=(const DesktopInstance&)=delete;
};
}
