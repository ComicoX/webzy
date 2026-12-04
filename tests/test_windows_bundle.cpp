#include "check.h"
#include "platform/windows_bundle.h"
#include <archive.h>
#include <archive_entry.h>
#include <chrono>
#include <vector>
namespace {
using namespace platform::windows_update;
namespace fs=std::filesystem;
using Files=std::vector<std::pair<std::string,std::string>>;
bool make_zip(const fs::path& path,const Files& files){
    auto* a=archive_write_new();if(!a)return false;
    bool ok=archive_write_set_format_zip(a)==ARCHIVE_OK;
#ifdef _WIN32
    ok=ok&&archive_write_open_filename_w(a,path.c_str())==ARCHIVE_OK;
#else
    ok=ok&&archive_write_open_filename(a,path.c_str())==ARCHIVE_OK;
#endif
    for(const auto& [name,data]:files){
        if(!ok)break;
        auto* e=archive_entry_new();archive_entry_set_pathname(e,name.c_str());archive_entry_set_filetype(e,AE_IFREG);archive_entry_set_perm(e,0644);archive_entry_set_size(e,static_cast<la_int64_t>(data.size()));
        ok=archive_write_header(a,e)==ARCHIVE_OK&&archive_write_data(a,data.data(),data.size())==static_cast<la_ssize_t>(data.size());archive_entry_free(e);
    }
    const auto closed=archive_write_close(a);archive_write_free(a);return ok&&closed==ARCHIVE_OK;
}
}
void run_windows_bundle_tests(){
    const auto root=fs::temp_directory_path()/("webzy-bundle-test-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directory(root);
    struct Cleanup{fs::path p;~Cleanup(){std::error_code ec;fs::remove_all(p,ec);}} cleanup{root};
    const Files valid={{"webzy.exe","exe"},{"webzy-updater.exe","helper"},{"SDL2.dll","dll"},{"libass-9.dll","dll"},{"ca-bundle.crt","ca"},{"largeIcon.png","icon"},{std::string(marker_name),std::string(marker_contents)}};
    unsigned n=0;
    auto run=[&](Files files,bool expected){auto dest=root/std::to_string(++n);fs::create_directory(dest);auto zip=root/"test.zip";CHECK(make_zip(zip,files),"write ZIP fixture");auto result=extract_bundle(zip,dest);CHECK(bool(result)==expected,"portable ZIP extraction validation");};
    run(valid,true);
    for(auto name:{"../escape.dll","folder/a.dll","C:evil.dll","a.dll:stream","CON.dll","NUL.dll","SDL2.DLL",".dll","unexpected.exe","user.json"}){auto files=valid;files.emplace_back(name,"bad");run(files,false);}
    auto missing=valid;missing.pop_back();run(missing,false);
    auto wrong=valid;wrong.back().second="wrong marker";run(wrong,false);
    auto empty=valid;empty.front().second.clear();run(empty,false);
    CHECK(!fs::exists(root/"escape.dll"),"no traversal output");
}
