#include "platform/windows_update.h"
#include "platform/windows_update_process.h"
#include "platform/windows_bundle.h"
#include "platform/update_download.h"
#include "app/storage.h"
#include "util/log.h"
#include <objbase.h>
#include <algorithm>
namespace platform::windows_update {
namespace {
using R=util::Result<bool>;
struct Stage {fs::path dir;bool retain=false;~Stage(){if(!retain&&!dir.empty()){std::error_code ec;fs::remove_all(dir,ec);}}};
fs::path managed_path(){
    auto exe=executable_path();if(exe.empty()||!same_path(exe.filename(),L"webzy.exe")||!ordinary_path(exe,false))return {};
    auto dir=exe.parent_path();if(dir==dir.root_path()||!dedicated_bundle(dir))return {};
    std::error_code ec;auto config=fs::absolute(fs::path(app::FileStorage::default_dir()),ec).lexically_normal();
    if(ec||beneath(config,dir))return {}; // never move the user's data directory
    return dir;
}
bool stable_version(std::string_view s){
    unsigned parts=0;while(!s.empty()){auto dot=s.find('.');auto part=s.substr(0,dot);if(part.empty()||part.size()>9||(part.size()>1&&part.front()=='0')||!std::all_of(part.begin(),part.end(),[](char c){return c>='0'&&c<='9';}))return false;++parts;if(dot==s.npos)return parts==3;s.remove_prefix(dot+1);}return false;
}
}
bool managed_install(){try{return !managed_path().empty();}catch(const std::exception&){return false;}}
R install_update(const app::UpdatePackage& package){
    try{
        auto target=managed_path();if(target.empty())return R::fail("Windows updates require a writable, dedicated Webzy portable bundle; install the complete ZIP first");
        if(!stable_version(package.version)||package.url!=std::string("https://github.com/ComicoX/webzy/releases/download/v")+package.version+"/webzy-"+package.version+"-windows-x86_64.zip"||package.sha256.size()!=64)return R::fail("Invalid Windows update package");
        GUID id{};if(CoCreateGuid(&id)!=S_OK)return R::fail("Cannot create update transaction ID");
        wchar_t guid[40]{};if(!StringFromGUID2(id,guid,40))return R::fail("Cannot format update transaction ID");
        auto txn=target.parent_path()/(L".webzy-update-"+std::wstring(guid));
        Stage stage; if(!CreateDirectoryW(txn.c_str(),nullptr))return R::fail("Cannot create sibling update directory; check installation permissions");
        stage.dir=txn;
        auto zip=txn/L"package.zip",next=txn/L"new",helper=txn/L"webzy-updater.exe";
        auto result=platform::download_update(package,zip,max_download);if(!result)return result;
        if(!CreateDirectoryW(next.c_str(),nullptr))return R::fail("Cannot create update extraction directory");
        result=extract_bundle(zip,next);if(!result)return result;
        std::error_code ec;fs::remove(zip,ec);if(ec)return R::fail("Cannot remove downloaded ZIP after extraction");
        auto version=std::wstring(package.version.begin(),package.version.end());
        if(!check_process(next/L"webzy.exe",L"--verify-update-version "+version)||!check_process(next/L"webzy-updater.exe",L"--self-test"))return R::fail("New Windows bundle is incompatible or has the wrong version; existing installation preserved");
        if(!same_path(managed_path(),target)||!CopyFileW((target/L"webzy-updater.exe").c_str(),helper.c_str(),TRUE)||!check_process(helper,L"--self-test"))return R::fail("Cannot prepare Windows update helper; existing installation preserved");
        // Only this synchronizable process handle is inherited; no sockets,
        // files, credentials or arbitrary parent handles cross the boundary.
        Handle parent; if(!DuplicateHandle(GetCurrentProcess(),GetCurrentProcess(),GetCurrentProcess(),&parent.value,SYNCHRONIZE,TRUE,0))return R::fail("Cannot create updater shutdown handle");
        Handle child;auto args=L"--apply "+handle_arg(parent.value)+L" \""+target.wstring()+L"\"";
        if(!launch(helper,txn,args,child,parent.value))return R::fail("Cannot launch Windows updater; existing installation preserved");
        stage.retain=true;WLOG_I("Windows update helper started");return R::ok(true);
    }catch(const std::exception&){return R::fail("Windows update staging failed; existing installation preserved");}
}
}
