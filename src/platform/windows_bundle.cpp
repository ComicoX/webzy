#include "platform/windows_bundle.h"
#include <archive.h>
#include <archive_entry.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <memory>
#include <set>
#include <string>
namespace platform::windows_update {
namespace fs=std::filesystem;
using R=util::Result<bool>;
namespace {
std::string fold(std::string_view name){std::string s(name);for(auto& c:s)if(c>='A'&&c<='Z')c=static_cast<char>(c-'A'+'a');return s;}
}
R extract_bundle(const fs::path& zip,const fs::path& dest){
    std::error_code ec;if(!fs::is_directory(dest,ec)||ec||!fs::is_empty(dest,ec)||ec)return R::fail("Update extraction requires a new empty directory");
    std::unique_ptr<archive,decltype(&archive_read_free)> reader(archive_read_new(),archive_read_free);
    if(!reader||archive_read_support_format_zip_seekable(reader.get())!=ARCHIVE_OK)return R::fail("Cannot initialize ZIP reader");
#ifdef _WIN32
    const auto opened=archive_read_open_filename_w(reader.get(),zip.c_str(),65536);
#else
    const auto opened=archive_read_open_filename(reader.get(),zip.c_str(),65536);
#endif
    if(opened!=ARCHIVE_OK)return R::fail("Cannot open update ZIP");
    std::set<std::string> seen;size_t total=0;archive_entry* entry=nullptr;int result=0;
    while((result=archive_read_next_header(reader.get(),&entry))==ARCHIVE_OK){
        const char* raw=archive_entry_pathname(entry);if(!raw||!bundle_name(raw)||archive_entry_filetype(entry)!=AE_IFREG||archive_entry_symlink(entry)||archive_entry_hardlink(entry)||archive_entry_is_encrypted(entry)!=0||!archive_entry_size_is_set(entry))return R::fail("Unsafe or unsupported ZIP entry");
        std::string name(raw);if(seen.size()>=512||!seen.insert(fold(name)).second)return R::fail("Duplicate or excessive ZIP entries");
        const auto size=archive_entry_size(entry);if(size<=0||static_cast<uint64_t>(size)>max_unpacked-total)return R::fail("Invalid or oversized ZIP entry");
        std::ofstream out(dest/name,std::ios::binary);if(!out)return R::fail("Cannot create staged update file");
        std::array<char,65536> buf{};size_t written=0;
        for(;;){const auto n=archive_read_data(reader.get(),buf.data(),buf.size());if(n==0)break;if(n<0||static_cast<uint64_t>(n)>static_cast<uint64_t>(size)-written)return R::fail("Corrupt or oversized ZIP data");out.write(buf.data(),static_cast<std::streamsize>(n));if(!out)return R::fail("Cannot write staged update file");written+=static_cast<size_t>(n);}
        out.close();if(!out||written!=static_cast<size_t>(size))return R::fail("Incomplete staged update file");total+=written;
    }
    if(result!=ARCHIVE_EOF||archive_read_close(reader.get())!=ARCHIVE_OK)return R::fail("Corrupt update ZIP");
    for(auto required:{"webzy.exe","webzy-updater.exe","sdl2.dll","libass-9.dll","ca-bundle.crt","largeicon.png",".webzy-portable-bundle"})if(!seen.contains(required))return R::fail("Update bundle missing required runtime or metadata");
    // Canonical application/helper names are mandatory even on case-sensitive
    // filesystems used for tests; actual Windows DLL lookup is case-insensitive.
    if(!bundle_marker(dest)||!fs::is_regular_file(dest/"webzy.exe",ec)||ec||!fs::is_regular_file(dest/"webzy-updater.exe",ec)||ec)return R::fail("Invalid portable bundle marker or executable names");
    return R::ok(true);
}
}
