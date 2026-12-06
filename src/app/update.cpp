#include "app/update.h"
#include "util/json.h"
#include <array>
#include <algorithm>
#include <charconv>
#include <cctype>
namespace app {
namespace {
using Version=std::array<unsigned,3>;
std::optional<Version> version_parts(std::string_view v){
    Version out{};
    for(size_t i=0;i<out.size();++i){auto at=v.find('.');if((i<2&&at==v.npos)||(i==2&&at!=v.npos))return {};auto part=v.substr(0,at);if(part.empty()||part.size()>9||(part.size()>1&&part.front()=='0'))return {};auto [p,e]=std::from_chars(part.data(),part.data()+part.size(),out[i]);if(e!=std::errc{}||p!=part.data()+part.size())return {};if(i<2)v.remove_prefix(at+1);}
    return out;
}
// Only locally generated suffixes are accepted for installed builds. Remote tags
// and manifests must remain plain numeric versions.
bool local_suffix(std::string_view s){
    if(s=="local")return true;
    if(!s.starts_with('g'))return false;
    s.remove_prefix(1);
    if(s.ends_with("-dirty"))s.remove_suffix(6);
    return s.size()>=7&&s.size()<=40&&std::all_of(s.begin(),s.end(),[](char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f');});
}
bool safe_component(std::string_view v){return !v.empty()&&v.size()<=100&&v!="."&&v!=".."&&std::all_of(v.begin(),v.end(),[](unsigned char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.';});}
net::HttpRequest request(std::string url,bool redirect){net::HttpRequest q;q.url=std::move(url);q.headers={{"Accept","application/json"}};q.timeout_ms=15000;q.max_body_bytes=1024*1024;q.follow_redirects=redirect;q.https_only=true;return q;}
std::string download_base(std::string_view repo,std::string_view v){return "https://github.com/"+std::string(repo)+"/releases/download/v"+std::string(v)+"/";}
}
bool valid_update_repository(std::string_view repo){auto pos=repo.find('/');return pos!=repo.npos&&safe_component(repo.substr(0,pos))&&safe_component(repo.substr(pos+1));}
util::Result<UpdateRelease> check_update(net::IHttpClient& http,std::string_view repo,std::string_view installed,std::string_view platform){
    using R=util::Result<UpdateRelease>;
    if(repo.empty())return R::fail("Update repository not configured");
    const auto dash=installed.find('-');
    const bool local=dash!=installed.npos;
    auto base=version_parts(installed.substr(0,dash));
    if(!valid_update_repository(repo)||!base||(local&&!local_suffix(installed.substr(dash+1))))return R::fail("Invalid update configuration");
    auto res=http.send(request("https://api.github.com/repos/"+std::string(repo)+"/releases/latest",false));
    if(!res.ok())return R::fail("Could not check releases",res.status);
    auto j=util::parse_json(res.body);if(!j||!j->is_object()||j->get("draft").as_bool()||j->get("prerelease").as_bool())return R::fail("No stable release found");
    auto tag=j->get("tag_name").as_string();if(!tag.starts_with('v'))return R::fail("Release tag must be vMAJOR.MINOR.PATCH");
    auto v=tag.substr(1);auto parsed=version_parts(v);if(!parsed)return R::fail("Invalid release version");
    if(platform=="windows-x86_64"&&(*parsed>*base||(local&&*parsed==*base))){
        const auto asset="webzy-"+v+"-windows-x86_64.zip";
        const auto manifest=std::string(kUpdateAppId)+"-"+v+".windows-x86_64.manifest.json";
        bool have_asset=false,have_manifest=false;
        for(const auto& item:j->get("assets").items()){
            have_asset|=item.get("name").as_string()==asset;
            have_manifest|=item.get("name").as_string()==manifest;
        }
        if(!have_asset||!have_manifest)return R::fail("No Windows package is published for the latest stable release");
    }
    const bool migration=platform=="webos-migration";
    if(migration&&*parsed>=*base){
        const auto asset="webzy-"+v+"-webos-arm.ipk";
        const auto manifest=std::string(kUpdateAppId)+"-"+v+".manifest.json";
        bool have_asset=false,have_manifest=false;
        for(const auto& item:j->get("assets").items()){
            have_asset|=item.get("name").as_string()==asset;
            have_manifest|=item.get("name").as_string()==manifest;
        }
        if(!have_asset||!have_manifest)return R::fail("The new Webzy package is not available yet");
    }
    auto notes=j->get("body").as_string();
    return R::ok({v,std::move(notes),*parsed>*base||((local||migration)&&*parsed==*base)});
}
util::Result<UpdatePackage> update_package(net::IHttpClient& http,std::string_view repo,std::string_view version,std::string_view platform){
    using R=util::Result<UpdatePackage>;
    if(!valid_update_repository(repo)||!version_parts(version))return R::fail("Invalid package release");
    const bool migration=platform=="webos-migration";
    if(migration)platform="webos";
    if(platform!="webos"&&platform!="linux-x86_64"&&platform!="windows-x86_64")return R::fail("Unsupported update platform");
    const bool tv=platform=="webos";
    auto base=download_base(repo,version);
    std::string suffix=".";if(!tv){suffix+=platform;suffix+='.';}suffix+="manifest.json";
    auto res=http.send(request(base+std::string(kUpdateAppId)+"-"+std::string(version)+suffix,true));
    if(res.status==404&&platform!="windows-x86_64")res=http.send(request(base+std::string(kUpdateAppId)+suffix,true));
    if(!res.ok())return R::fail("Release package manifest unavailable",res.status);
    auto j=util::parse_json(res.body);if(!j||j->get("id").as_string()!=kUpdateAppId||j->get("version").as_string()!=version)return R::fail("Package manifest identity/version mismatch");
    if(!tv&&j->get("platform").as_string()!=platform)return R::fail("Package platform mismatch");
    auto file=j->get(tv?"ipkUrl":"file").as_string(),sha=tv?j->get("ipkHash").get("sha256").as_string():j->get("sha256").as_string();
    std::string versioned="webzy-";versioned+=version;versioned+='-';versioned+=platform;if(platform=="windows-x86_64")versioned+=".zip";
    const bool valid_file=tv?(migration?file==versioned+"-arm.ipk":file.ends_with(".ipk")):platform=="windows-x86_64"?file==versioned:(file=="webzy-linux-x86_64"||file==versioned);
    if(!safe_component(file)||!valid_file||sha.size()!=64||!std::all_of(sha.begin(),sha.end(),[](unsigned char c){return (c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F');}))return R::fail("Invalid package filename or SHA-256");
    for(auto& c:sha)c=char(std::tolower(static_cast<unsigned char>(c)));
    return R::ok({std::string(version),base+file,sha});
}
}
