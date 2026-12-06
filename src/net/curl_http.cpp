#include "net/curl_http.h"
#include "net/plex_direct_resolve.h"

#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <string_view>

#include "util/log.h"

namespace net {

namespace {
struct BodySink {
    HttpResponse& response;
    size_t max;
    int sample_ms;
    std::chrono::steady_clock::time_point first{};
};
size_t on_body(char* p, size_t sz, size_t n, void* user) {
    auto& sink = *static_cast<BodySink*>(user);
    auto& out = sink.response;
    const size_t bytes = sz*n;
    if (sink.sample_ms > 0) {
        if (sink.max && bytes > sink.max - out.sample_bytes) return 0;
        if (!bytes) return 0;
        const auto now = std::chrono::steady_clock::now();
        if (!out.sample_bytes) sink.first = now;
        out.sample_bytes += bytes;
        out.sample_seconds = std::chrono::duration<double>(now-sink.first).count();
        if (out.sample_seconds >= sink.sample_ms/1000.0) {
            out.sample_stopped = true;
            return 0; // intentional bounded sample; no media is retained
        }
        return bytes;
    }
    if (sink.max && bytes > sink.max - out.body.size()) return 0;
    out.body.append(p, bytes);
    return bytes;
}
size_t on_header(char* p,size_t sz,size_t n,void* user){
    auto& out=*static_cast<HttpResponse*>(user);std::string_view line(p,sz*n);
    if(line.starts_with("HTTP/")){out.content_range.clear();out.content_encoding.clear();}
    auto capture=[&](std::string_view key,std::string& value){
        if(line.size()<key.size()||!std::equal(key.begin(),key.end(),line.begin(),[](char a,char b){return a==(b>='A'&&b<='Z'?b+('a'-'A'):b);}))return;
        auto field=line.substr(key.size());while(!field.empty()&&(field.front()==' '||field.front()=='\t'))field.remove_prefix(1);
        while(!field.empty()&&(field.back()=='\r'||field.back()=='\n'||field.back()==' '||field.back()=='\t'))field.remove_suffix(1);
        if(field.size()<=128)value=std::string(field);else value="invalid";
    };
    capture("content-range:",out.content_range);
    capture("content-encoding:",out.content_encoding);
    return sz*n;
}
int on_progress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    const auto& cancel = *static_cast<const Cancelled*>(user);
    try { return cancel && cancel() ? 1 : 0; } catch (...) { return 1; }
}
}  // namespace

CurlHttp::CurlHttp() { curl_global_init(CURL_GLOBAL_DEFAULT); }
CurlHttp::~CurlHttp() { curl_global_cleanup(); }

HttpResponse CurlHttp::send(const HttpRequest& req) {
    HttpResponse out;
    if (req.cancelled && req.cancelled()) { out.error = "cancelled"; return out; }
    CURL* h = curl_easy_init();
    if (!h) { out.error = "curl init failed"; return out; }
    curl_slist* hdrs = nullptr;
    for (const auto& [k, v] : req.headers) hdrs = curl_slist_append(hdrs, (k + ": " + v).c_str());

    curl_easy_setopt(h, CURLOPT_URL, req.url.c_str());
    curl_slist* resolve=nullptr;
    if(auto mapping=plex_direct_lan_resolve(req.url)){
        resolve=curl_slist_append(nullptr,mapping->c_str());
        if(resolve)curl_easy_setopt(h,CURLOPT_RESOLVE,resolve);
    }
    if (const char* ca = std::getenv("SSL_CERT_FILE"); ca && *ca) curl_easy_setopt(h, CURLOPT_CAINFO, ca);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, on_body);
    BodySink sink{out,req.max_body_bytes,req.sample_duration_ms};
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &sink);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, &out);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, req.follow_redirects ? 1L : 0L);
    curl_easy_setopt(h, CURLOPT_MAXREDIRS, 5L);
    if(req.https_only){
#if LIBCURL_VERSION_NUM >= 0x075500
        curl_easy_setopt(h,CURLOPT_PROTOCOLS_STR,"https");curl_easy_setopt(h,CURLOPT_REDIR_PROTOCOLS_STR,"https");
#else
        curl_easy_setopt(h,CURLOPT_PROTOCOLS,CURLPROTO_HTTPS);curl_easy_setopt(h,CURLOPT_REDIR_PROTOCOLS,CURLPROTO_HTTPS);
#endif
    }
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);  // required when used from threads
    curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, req.sample_duration_ms>0?"identity":"");
    if(req.sample_duration_ms>0)curl_easy_setopt(h,CURLOPT_HTTP_CONTENT_DECODING,0L);
    curl_easy_setopt(h, CURLOPT_USERAGENT, "Webzy/0.1");
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, static_cast<long>(req.timeout_ms));
    if (req.cancelled) {
        curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, on_progress);
        curl_easy_setopt(h, CURLOPT_XFERINFODATA, &req.cancelled);
    }
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(std::min(req.timeout_ms, 8000)));
    if (req.method == "POST") {
        curl_easy_setopt(h, CURLOPT_POST, 1L);
        curl_easy_setopt(h, CURLOPT_POSTFIELDSIZE, static_cast<long>(req.body.size()));
        curl_easy_setopt(h, CURLOPT_COPYPOSTFIELDS, req.body.c_str());
    } else if (req.method != "GET") {
        curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, req.method.c_str());
        if (!req.body.empty()) curl_easy_setopt(h, CURLOPT_COPYPOSTFIELDS, req.body.c_str());
    }

    const auto t0 = std::chrono::steady_clock::now();
    const CURLcode rc = curl_easy_perform(h);
    if (rc != CURLE_OK && !(rc==CURLE_WRITE_ERROR&&out.sample_stopped)) out.error = curl_easy_strerror(rc);
    else {
        long code = 0;
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
        out.status = static_cast<int>(code);
    }
    curl_easy_getinfo(h, CURLINFO_TOTAL_TIME, &out.elapsed_seconds);
    const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    const bool image = req.url.find("/photo/:/transcode") != std::string::npos;
    const auto lvl = (!out.error.empty() || out.status >= 400) ? util::LogLevel::Warn : (image ? util::LogLevel::Debug : util::LogLevel::Info);
    util::logf(lvl, "HTTP %s %s -> %s (%ld ms, %zu bytes)", req.method.c_str(), req.url.c_str(),
               out.error.empty() ? std::to_string(out.status).c_str() : out.error.c_str(), ms, req.sample_duration_ms>0?out.sample_bytes:out.body.size());
    curl_slist_free_all(hdrs);
    curl_easy_cleanup(h);
    curl_slist_free_all(resolve);
    return out;
}

}  // namespace net
