#pragma once
#include <windows.h>
#include "platform/windows_bundle.h"
#include <filesystem>
#include <string>
#include <vector>
#include <charconv>
#include <cstdint>
#include <string_view>
namespace platform::windows_update {
namespace fs=std::filesystem;
struct Handle {
    HANDLE value=nullptr;
    explicit Handle(HANDLE h=nullptr):value(h){}
    ~Handle(){if(value&&value!=INVALID_HANDLE_VALUE)CloseHandle(value);}
    Handle(const Handle&)=delete;
    Handle& operator=(const Handle&)=delete;
};
inline fs::path executable_path(){
    std::wstring path(32768,L'\0');const DWORD n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!n||n>=path.size())return {};
    path.resize(n);return fs::path(path);
}
inline bool ordinary_path(const fs::path& path,bool directory){
    if(!path.is_absolute())return false;
    const DWORD attr=GetFileAttributesW(path.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES||(attr&FILE_ATTRIBUTE_REPARSE_POINT)||bool(attr&FILE_ATTRIBUTE_DIRECTORY)!=directory)return false;
    for(auto p=path.parent_path();!p.empty()&&p!=p.root_path();p=p.parent_path()){
        const DWORD a=GetFileAttributesW(p.c_str());if(a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT))return false;
    }
    return true;
}
inline bool same_path(const fs::path& a,const fs::path& b){return CompareStringOrdinal(a.c_str(),-1,b.c_str(),-1,TRUE)==CSTR_EQUAL;}
inline bool beneath(const fs::path& child,const fs::path& parent){for(auto p=child;!p.empty();p=p.parent_path()){if(same_path(p,parent))return true;if(p==p.root_path())break;}return false;}
inline bool dedicated_bundle(const fs::path& dir){
    if(!ordinary_path(dir,true)||!ordinary_path(dir/std::string(marker_name),false)||!bundle_marker(dir)||!ordinary_path(dir/L"webzy.exe",false)||!ordinary_path(dir/L"webzy-updater.exe",false))return false;
    std::error_code ec;
    for(fs::directory_iterator it(dir,ec),end;!ec&&it!=end;it.increment(ec)){
        const auto name=it->path().filename().string();
        if((!bundle_name(name)&&name!=".webzy-development-bundle")||!ordinary_path(it->path(),false))return false;
    }
    return !ec;
}
// All arguments are fixed switches, decimal values, or validated absolute
// Windows paths (no quotes, and no trailing separator). No shell is involved.
inline bool launch(const fs::path& exe,const fs::path& cwd,const std::wstring& args,Handle& process,HANDLE inherit=nullptr){
    auto cmd=L"\""+exe.wstring()+L"\"";if(!args.empty()){cmd+=L" ";cmd+=args;}
    STARTUPINFOEXW si{};PROCESS_INFORMATION pi{};si.StartupInfo.cb=inherit?sizeof(si):sizeof(STARTUPINFOW);
    std::vector<unsigned char> attributes;
    if(inherit){
        SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,1,0,&bytes);if(!bytes)return false;
        attributes.resize(bytes);si.lpAttributeList=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
        if(!InitializeProcThreadAttributeList(si.lpAttributeList,1,0,&bytes))return false;
        if(!UpdateProcThreadAttribute(si.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,&inherit,sizeof(inherit),nullptr,nullptr)){DeleteProcThreadAttributeList(si.lpAttributeList);return false;}
    }
    const BOOL ok=CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,inherit?TRUE:FALSE,inherit?EXTENDED_STARTUPINFO_PRESENT:0,nullptr,cwd.c_str(),&si.StartupInfo,&pi);
    if(inherit)DeleteProcThreadAttributeList(si.lpAttributeList);
    if(!ok)return false;
    CloseHandle(pi.hThread);process.value=pi.hProcess;return true;
}
inline bool check_process(const fs::path& exe,const std::wstring& args,DWORD timeout=20000){
    Handle process;if(!launch(exe,exe.parent_path(),args,process))return false;
    if(WaitForSingleObject(process.value,timeout)!=WAIT_OBJECT_0){TerminateProcess(process.value,1);WaitForSingleObject(process.value,10000);return false;}
    DWORD code=1;return GetExitCodeProcess(process.value,&code)&&code==0;
}
inline std::wstring handle_arg(HANDLE handle){return std::to_wstring(reinterpret_cast<uintptr_t>(handle));}
inline HANDLE parse_handle(std::string_view text){uintptr_t value=0;const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);return error==std::errc{}&&end==text.data()+text.size()&&value?reinterpret_cast<HANDLE>(value):nullptr;}
}
