#pragma once
#include "util/result.h"
#include <filesystem>
#include <fstream>
#include <string_view>
namespace platform::windows_update {
inline constexpr std::string_view marker_name=".webzy-portable-bundle";
inline constexpr std::string_view marker_contents="Webzy portable bundle v1\n";
inline constexpr size_t max_download=512u*1024u*1024u;
inline constexpr size_t max_unpacked=1024u*1024u*1024u;
// Only the flat, bounded portable ZIP format is accepted. No paths, links,
// duplicate case-folded names, encrypted entries or Windows reserved names.
util::Result<bool> extract_bundle(const std::filesystem::path& zip,const std::filesystem::path& dest);
inline bool bundle_name(std::string_view name){
    if(name.empty()||name.size()>120||name.back()=='.')return false;
    std::string lower;
    for(char c:name){
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='+'))return false;
        lower+=c>='A'&&c<='Z'?static_cast<char>(c-'A'+'a'):c;
    }
    auto stem=lower.substr(0,lower.find('.'));
    if(stem=="con"||stem=="prn"||stem=="aux"||stem=="nul"||((stem.starts_with("com")||stem.starts_with("lpt"))&&stem.size()==4&&stem[3]>='0'&&stem[3]<='9'))return false;
    return lower=="webzy.exe"||lower=="webzy-updater.exe"||lower=="ca-bundle.crt"||lower=="largeicon.png"||lower=="appfont.ttf"||name==marker_name||(!stem.empty()&&lower.ends_with(".dll"));
}
inline bool bundle_marker(const std::filesystem::path& dir){
    std::error_code ec;const auto path=dir/std::string(marker_name);
    if(std::filesystem::is_symlink(std::filesystem::symlink_status(path,ec))||ec||std::filesystem::file_size(path,ec)!=marker_contents.size()||ec)return false;
    std::ifstream in(path,std::ios::binary);std::string value(marker_contents.size(),'\0');in.read(value.data(),static_cast<std::streamsize>(value.size()));return in&&value==marker_contents;
}

}
