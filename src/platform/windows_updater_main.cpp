// Independent native helper: runs outside the installation being replaced.
#include "platform/windows_update_process.h"
#include "platform/windows_bundle.h"
#include <shellapi.h>
#include <fstream>
#include <cstdio>
namespace {
using namespace platform::windows_update;
void report(const fs::path& txn,const char* text){std::ofstream log(txn/L"update.log",std::ios::app);log<<text<<"\n";std::fprintf(stderr,"Webzy updater: %s\n",text);}
bool valid_dir(const fs::path& path){return dedicated_bundle(path);}
void relaunch_old(const fs::path& target,const fs::path& txn){Handle child;if(!launch(target/L"webzy.exe",target,L"",child))report(txn,"Could not relaunch the previous Webzy; reopen it manually.");}
int apply(HANDLE parent,const fs::path& target){
    const auto txn=executable_path().parent_path();auto next=txn/L"new",backup=txn/L"old",failed=txn/L"failed";
    if(!parent||!ordinary_path(txn,true)||!txn.filename().wstring().starts_with(L".webzy-update-")||!same_path(txn.parent_path(),target.parent_path())||!valid_dir(target)||!valid_dir(next)||GetFileAttributesW(backup.c_str())!=INVALID_FILE_ATTRIBUTES||GetFileAttributesW(failed.c_str())!=INVALID_FILE_ATTRIBUTES)return 2;
    Handle parent_handle(parent);report(txn,"Waiting for the previous Webzy process to exit.");
    if(WaitForSingleObject(parent_handle.value,120000)!=WAIT_OBJECT_0){report(txn,"Previous process did not exit; installation untouched.");return 3;}
    if(!valid_dir(target)||!valid_dir(next)){report(txn,"Bundle changed during shutdown; installation untouched.");return 4;}
    // Same-volume directory renames preserve the complete old DLL closure and
    // never merge old and new binaries. Backup is retained for manual recovery.
    if(!MoveFileExW(target.c_str(),backup.c_str(),MOVEFILE_WRITE_THROUGH)){report(txn,"Could not move the old installation (permissions or files still in use).");relaunch_old(target,txn);return 5;}
    if(!MoveFileExW(next.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH)){
        if(MoveFileExW(backup.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH)){report(txn,"Could not activate the new bundle; previous installation restored.");relaunch_old(target,txn);}else report(txn,"Could not restore automatically; move the old folder from this transaction back to the installation path.");return 6;
    }
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};Handle ready(CreateEventW(&security,TRUE,FALSE,nullptr));Handle child;
    if(ready.value&&launch(target/L"webzy.exe",target,L"--windows-update-started "+handle_arg(ready.value),child,ready.value)){
        HANDLE wait[]={ready.value,child.value};auto state=WaitForMultipleObjects(2,wait,FALSE,45000);
        if(state==WAIT_OBJECT_0){report(txn,"Updated Webzy reached its first UI frame. Previous bundle retained in old/.");return 0;}
        if(state!=WAIT_OBJECT_0+1){TerminateProcess(child.value,1);if(WaitForSingleObject(child.value,10000)!=WAIT_OBJECT_0){report(txn,"Updated process is still running; backup retained, manual recovery required.");return 7;}}
    }
    report(txn,"Updated Webzy did not reach its first UI frame; attempting rollback.");
    if(!MoveFileExW(target.c_str(),failed.c_str(),MOVEFILE_WRITE_THROUGH)||!MoveFileExW(backup.c_str(),target.c_str(),MOVEFILE_WRITE_THROUGH)){report(txn,"Rollback could not finish; previous bundle retained in old/ for manual recovery.");return 8;}
    report(txn,"Previous bundle restored.");relaunch_old(target,txn);return 9;
}
}
int main(){
    int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);if(!argv)return 1;
    int result=1;
    if(argc==2&&std::wstring_view(argv[1])==L"--self-test")result=0;
    else if(argc==4&&std::wstring_view(argv[1])==L"--apply"){
        std::wstring value(argv[2]);std::string narrow(value.begin(),value.end());
        try{result=apply(parse_handle(narrow),fs::path(argv[3]));}catch(const std::exception&){result=10;}
    }
    LocalFree(argv);return result;
}
