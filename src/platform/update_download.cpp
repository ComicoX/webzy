#include "platform/update_download.h"
#include <curl/curl.h>
#include <openssl/evp.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#ifdef _WIN32
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace platform {
namespace {
using R=util::Result<bool>;
struct Sink { FILE* file; EVP_MD_CTX* hash; size_t limit; size_t size=0; };
size_t write_package(char* data,size_t size,size_t count,void* context){
    auto& sink=*static_cast<Sink*>(context);
    if(size==0||count==0)return 0;
    if(count>(sink.limit-sink.size)/size)return 0;
    const auto n=size*count;
    if(fwrite(data,1,n,sink.file)!=n||EVP_DigestUpdate(sink.hash,data,n)!=1)return 0;
    sink.size+=n;return n;
}
}
R download_update(const app::UpdatePackage& package,const std::filesystem::path& path,size_t limit){
    const auto close_file = [](FILE* f) { fclose(f); };
    std::unique_ptr<FILE,decltype(close_file)> file(
#ifdef _WIN32
        _wfopen(path.c_str(),L"wb"),
#else
        fopen(path.c_str(),"wb"),
#endif
        close_file);
    if(!file)return R::fail("Cannot create update package file");
#ifndef _WIN32
    if(fchmod(fileno(file.get()),0600)!=0)return R::fail("Cannot protect update package file");
#endif
    std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> hash(EVP_MD_CTX_new(),EVP_MD_CTX_free);
    if(!hash||EVP_DigestInit_ex(hash.get(),EVP_sha256(),nullptr)!=1)return R::fail("Cannot initialize SHA-256");
    std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> curl(curl_easy_init(),curl_easy_cleanup);
    if(!curl)return R::fail("Cannot initialize package download");
    Sink sink{file.get(),hash.get(),limit};
    auto* h=curl.get();curl_easy_setopt(h,CURLOPT_URL,package.url.c_str());
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(h,CURLOPT_PROTOCOLS_STR,"https");curl_easy_setopt(h,CURLOPT_REDIR_PROTOCOLS_STR,"https");
#else
    curl_easy_setopt(h,CURLOPT_PROTOCOLS,CURLPROTO_HTTPS);curl_easy_setopt(h,CURLOPT_REDIR_PROTOCOLS,CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(h,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYHOST,2L);
    if(const auto* ca=getenv("SSL_CERT_FILE");ca&&*ca)curl_easy_setopt(h,CURLOPT_CAINFO,ca);
    curl_easy_setopt(h,CURLOPT_USERAGENT,"Webzy updater");curl_easy_setopt(h,CURLOPT_FOLLOWLOCATION,1L);curl_easy_setopt(h,CURLOPT_MAXREDIRS,5L);
    curl_easy_setopt(h,CURLOPT_NOSIGNAL,1L);curl_easy_setopt(h,CURLOPT_CONNECTTIMEOUT_MS,10000L);curl_easy_setopt(h,CURLOPT_TIMEOUT_MS,300000L);
    curl_easy_setopt(h,CURLOPT_FAILONERROR,1L);curl_easy_setopt(h,CURLOPT_MAXFILESIZE_LARGE,curl_off_t(limit));
    curl_easy_setopt(h,CURLOPT_WRITEFUNCTION,write_package);curl_easy_setopt(h,CURLOPT_WRITEDATA,&sink);
    const auto result=curl_easy_perform(h);long status=0;curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&status);
    if(result!=CURLE_OK||status!=200||sink.size==0)return R::fail("Update package download failed or exceeded its size limit");
    if(fflush(file.get())||
#ifdef _WIN32
       _commit(_fileno(file.get()))
#else
       fsync(fileno(file.get()))
#endif
    )return R::fail("Cannot write update package");
    std::array<unsigned char,EVP_MAX_MD_SIZE> digest{};unsigned n=0;
    if(EVP_DigestFinal_ex(hash.get(),digest.data(),&n)!=1||n!=32)return R::fail("Cannot calculate package checksum");
    std::string hex;constexpr char digits[]="0123456789abcdef";
    for(unsigned i=0;i<n;++i){hex+=digits[digest[i]>>4];hex+=digits[digest[i]&15];}
    if(hex!=package.sha256)return R::fail("Update package SHA-256 mismatch; not installed");
    return R::ok(true);
}
}
