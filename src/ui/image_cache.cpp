#include "ui/image_cache.h"
#include "util/log.h"
#include <filesystem>
#include <fstream>
#include <mutex>
#include <algorithm>
#include <vector>
#include <sstream>
#include <iomanip>
namespace {
namespace fs = std::filesystem;
constexpr uintmax_t kDiskBudget = 128 * 1024 * 1024;
constexpr uintmax_t kMaxImage = 12 * 1024 * 1024;
constexpr size_t kDiskEntries = 4096;
std::mutex disk_mutex;

// The cache directory is private to the app. Only hashed keys and compressed
// artwork are persisted, never URLs or authentication tokens in plaintext.
std::string disk_key(const std::string& url) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : url) { h ^= c; h *= 1099511628211ULL; }
    std::ostringstream o;
    o << std::hex << h;
    return o.str() + ".img";
}
struct DiskEntry { uintmax_t bytes; fs::file_time_type used; };
struct DiskIndex {
    std::unordered_map<std::string, DiskEntry> files;
    uintmax_t bytes = 0;
};
std::unordered_map<std::string, DiskIndex> indexes;

// Called under disk_mutex. Scan once per process, not once per downloaded
// image: a large existing cache must not stall every artwork worker.
DiskIndex& index_for(const std::string& dir) {
    auto [it, inserted] = indexes.try_emplace(dir);
    auto& index = it->second;
    if (!inserted) return index;
    std::error_code ec;
    for (fs::directory_iterator d(dir, ec), end; !ec && d != end; d.increment(ec)) {
        if (d->path().extension() != ".img" || !d->is_regular_file(ec)) { ec.clear(); continue; }
        const auto bytes = d->file_size(ec);
        if (ec) { ec.clear(); continue; }
        const auto time = d->last_write_time(ec);
        if (ec) { ec.clear(); continue; }
        index.files.emplace(d->path().filename().string(), DiskEntry{bytes, time});
        index.bytes += bytes;
    }
    return index;
}
void erase_entry(DiskIndex& index, const std::string& key) {
    auto it = index.files.find(key);
    if (it != index.files.end()) { index.bytes -= it->second.bytes; index.files.erase(it); }
}
void prune(const std::string& dir, DiskIndex& index) {
    if (index.bytes <= kDiskBudget && index.files.size() <= kDiskEntries) return;
    std::vector<std::pair<fs::file_time_type, std::string>> oldest;
    oldest.reserve(index.files.size());
    for (const auto& [key, e] : index.files) oldest.emplace_back(e.used, key);
    std::sort(oldest.begin(), oldest.end());
    for (const auto& [_, key] : oldest) {
        if (index.bytes <= kDiskBudget && index.files.size() <= kDiskEntries) break;
        std::error_code ec;
        fs::remove(fs::path(dir) / key, ec);
        if (!ec) erase_entry(index, key);
    }
}
void remove_disk(const std::string& dir, const std::string& url) {
    if (dir.empty()) return;
    std::lock_guard lock(disk_mutex);
    auto key = disk_key(url);
    auto& index = index_for(dir);
    std::error_code ec;
    fs::remove(fs::path(dir) / key, ec);
    if (!ec) erase_entry(index, key);
}
std::string read_disk(const std::string& dir, const std::string& url) {
    if (dir.empty()) return {};
    std::lock_guard lock(disk_mutex);
    const auto key = disk_key(url);
    auto& index = index_for(dir);
    auto p = fs::path(dir) / key;
    std::error_code ec;
    auto n = fs::file_size(p, ec);
    if (ec || n == 0 || n > kMaxImage) return {};
    auto t = fs::last_write_time(p, ec);
    const auto now = fs::file_time_type::clock::now();
    if (ec || now - t > std::chrono::hours(24 * 7)) return {};
    std::ifstream in(p, std::ios::binary);
    std::string b(n, 0);
    if (!in.read(b.data(), n)) return {};
    erase_entry(index, key);
    index.files.emplace(key, DiskEntry{n, now});
    index.bytes += n;
    return b;
}
void write_disk(const std::string& dir, const std::string& url, const std::string& b) {
    if (dir.empty() || b.empty() || b.size() > kMaxImage) return;
    std::lock_guard lock(disk_mutex);
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) return;
    fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
    if (ec) return;
    auto& index = index_for(dir);
    auto key = disk_key(url);
    auto p = fs::path(dir) / key, tmp = p;
    tmp += ".tmp";
    { std::ofstream f(tmp, std::ios::binary); if (!f.write(b.data(), b.size())) { fs::remove(tmp, ec); return; } }
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    if (ec) { fs::remove(tmp, ec); return; }
    fs::rename(tmp, p, ec);
    if (ec) { fs::remove(tmp, ec); return; }
    erase_entry(index, key);
    index.files.emplace(key, DiskEntry{b.size(), fs::file_time_type::clock::now()});
    index.bytes += b.size();
    prune(dir, index);
}
}


namespace ui {

ImageCache::DiskUsage ImageCache::disk_usage() const {
    if(disk_.empty())return {};
    std::lock_guard lock(disk_mutex);
    const auto& index=index_for(disk_);
    return {index.bytes,index.files.size()};
}
bool ImageCache::clear(){
    if(pending_||disk_prefetch_busy_)return false;
    disk_prefetch_.clear();
    for(const auto& [_, e]:map_)if(e.tex)r_.destroy_texture(e.tex);
    map_.clear();missing_.clear();textures_=0;bytes_=0;clock_=0;
    if(disk_.empty())return true;
    std::lock_guard lock(disk_mutex);
    std::error_code ec;
    fs::remove_all(disk_,ec);
    indexes.erase(disk_);
    return !ec;
}
ImageCache::~ImageCache(){
    for(const auto& [_, e]:map_) if(e.tex) r_.destroy_texture(e.tex);
}

namespace {
std::string scoped_cache_id(const std::string& scope_key,const std::string& url){
    return scope_key.empty()?url:"provider:"+scope_key+":"+url;
}
}
std::string ImageCache::disk_artwork_key(const std::string& url){return url.empty()?std::string{}:disk_key(url);}
std::string ImageCache::disk_artwork_key(const provider::Scope& scope,const std::string& url){
    return !scope.valid()||url.empty()?std::string{}:disk_key(scoped_cache_id(scope.key(),url));
}
void ImageCache::prefetch_disk(std::vector<std::string> urls){queue_prefetch(std::move(urls),{},true);}
void ImageCache::prefetch_disk(const provider::Scope& scope,std::vector<std::string> urls){
    if(scope.valid())queue_prefetch(std::move(urls),scope.key(),scope.kind==provider::Kind::Plex);
}
void ImageCache::queue_prefetch(std::vector<std::string> urls,const std::string& scope_key,bool redirects){
    if(disk_.empty())return;
    disk_prefetch_.clear();
    for(auto& url:urls){
        if(disk_prefetch_.size()>=50)break;
        if(url.empty()||std::any_of(disk_prefetch_.begin(),disk_prefetch_.end(),[&](const auto& entry){return entry.url==url;}))continue;
        auto id=scoped_cache_id(scope_key,url);
        disk_prefetch_.push_back({std::move(url),std::move(id),redirects,{}});
    }
}
void ImageCache::prefetch_scoped_disk(std::vector<ScopedArtwork> artwork){
    if(disk_.empty())return;
    disk_prefetch_.clear();
    for(auto& art:artwork){
        if(disk_prefetch_.size()>=50)break;
        if(!art.scope.valid()||art.url.empty())continue;
        auto id=scoped_cache_id(art.scope.key(),art.url);
        if(std::any_of(disk_prefetch_.begin(),disk_prefetch_.end(),[&](const auto& entry){return entry.cache_id==id;}))continue;
        bool redirects=art.scope.kind==provider::Kind::Plex&&art.headers.empty();
        disk_prefetch_.push_back({std::move(art.url),std::move(id),redirects,std::move(art.headers)});
    }
}
std::optional<int> ImageCache::missing_status(const std::string& id){
    auto it=missing_.find(id);if(it==missing_.end())return {};
    if(std::chrono::steady_clock::now()>=it->second.until){missing_.erase(it);return {};}
    return it->second.status;
}
void ImageCache::remember_missing(const std::string& id,int status){
    if(status!=404&&status!=410)return;
    if(missing_.size()>=512&&!missing_.contains(id)){
        auto oldest=std::min_element(missing_.begin(),missing_.end(),[](const auto& a,const auto& b){return a.second.until<b.second.until;});
        missing_.erase(oldest);
    }
    missing_.insert_or_assign(id,Missing{status,std::chrono::steady_clock::now()+std::chrono::minutes(5)});
}
void ImageCache::pump_disk_prefetch(){
    if(disk_.empty()||disk_prefetch_busy_||disk_prefetch_.empty()||pending_>=parallel_)return;
    while(!disk_prefetch_.empty()&&missing_status(disk_prefetch_.front().cache_id))disk_prefetch_.pop_front();
    if(disk_prefetch_.empty())return;
    // Do not fetch a file that a visible artwork job is already retrieving.
    if(pending_disk_ids_.contains(disk_prefetch_.front().cache_id))return;
    auto entry=std::move(disk_prefetch_.front());disk_prefetch_.pop_front();disk_prefetch_busy_=true;disk_prefetch_id_=entry.cache_id;
    auto* http=&http_;
    exec_.async<int>([http,entry=std::move(entry),disk=disk_]{
        auto supported=[](const std::string& b){return (b.size()>=3&&static_cast<unsigned char>(b[0])==0xff&&static_cast<unsigned char>(b[1])==0xd8&&static_cast<unsigned char>(b[2])==0xff)||(b.size()>=8&&b.compare(0,8,"\x89PNG\r\n\x1a\n",8)==0)||(b.size()>=12&&b.compare(0,4,"RIFF")==0&&b.compare(8,4,"WEBP")==0);};
        auto cached=read_disk(disk,entry.cache_id);
        if(supported(cached))return 0;
        if(!cached.empty())remove_disk(disk,entry.cache_id);
        net::HttpRequest rq;rq.url=entry.url;rq.timeout_ms=5000;rq.max_body_bytes=12*1024*1024;rq.follow_redirects=entry.redirects;
        rq.headers=entry.headers;rq.headers.emplace_back("Accept","image/jpeg,image/png,image/webp,*/*");
        auto r=http->send(rq);if(!r.ok())return r.status;
        const auto& b=r.body;
        if(!supported(b))return 0;
        write_disk(disk,entry.cache_id,b);return 0;
    },[this](int status){remember_missing(disk_prefetch_id_,status);disk_prefetch_busy_=false;disk_prefetch_id_.clear();},life_);
}
int ImageCache::get(const std::string& url,int max_side) {return get_impl(url,max_side,{},url);}
int ImageCache::get_scoped(const provider::Scope& scope,const std::string& url,int max_side,net::Headers headers){
    if(!scope.valid())return 0;
    return get_impl(url,max_side,{},scoped_cache_id(scope.key(),url),scope.kind==provider::Kind::Plex&&headers.empty(),std::move(headers));
}
int ImageCache::get_encoded(const std::string& key,std::string_view bytes,int max_side){
    return bytes.empty()?0:get_impl(key,max_side,bytes,key);
}
bool ImageCache::failed(const std::string& url,int max_side) const {
    auto it=map_.find(std::to_string(max_side)+":"+url);return it!=map_.end()&&it->second.failed;
}
bool ImageCache::loading(const std::string& url,int max_side) const {
    auto it=map_.find(std::to_string(max_side)+":"+url);return it!=map_.end()&&it->second.loading;
}
int ImageCache::cached_texture(const std::string& url,int max_side){
    auto it=map_.find(std::to_string(max_side)+":"+url);
    if(it==map_.end()||!it->second.tex)return 0;
    it->second.used=++clock_;
    return it->second.tex;
}
std::optional<int> ImageCache::response_status(const std::string& url,int max_side) const {
    auto it=map_.find(std::to_string(max_side)+":"+url);
    if(it==map_.end()||it->second.loading)return {};
    return it->second.status;
}
void ImageCache::forget_missing(const std::string& url,int max_side){
    missing_.erase(url);
    (void)max_side;
    for(auto it=map_.begin();it!=map_.end();){
        const auto sep=it->first.find(':');
        if(sep!=std::string::npos&&std::string_view(it->first).substr(sep+1)==url&&
           !it->second.loading&&it->second.failed&&(it->second.status==404||it->second.status==410))it=map_.erase(it);
        else ++it;
    }
}
int ImageCache::get_impl(const std::string& url,int max_side,std::string_view encoded,const std::string& cache_id,bool redirects,net::Headers headers) {
    if (url.empty() || !max_) return 0;
    const std::string key=std::to_string(max_side)+":"+cache_id;
    auto found=map_.find(key);
    // Keep an already decoded version of the exact same scoped image visible
    // while a requested size is queued. Never substitute another URL or provider.
    auto fallback=[&](){
        if(!encoded.empty())return 0;
        auto best=map_.end();
        for(auto it=map_.begin();it!=map_.end();++it){
            if(!it->second.tex)continue;
            const auto sep=it->first.find(':');
            if(sep==std::string::npos||std::string_view(it->first).substr(sep+1)!=cache_id)continue;
            if(best==map_.end()||it->second.bytes>best->second.bytes)best=it;
        }
        if(best==map_.end())return 0;
        best->second.used=++clock_;
        return best->second.tex;
    };
    if(found!=map_.end()){
        auto& current=found->second;
        current.used=++clock_;
        if(current.tex) return current.tex;
        if(current.loading || (current.failed && (current.attempts>=3 || std::chrono::steady_clock::now()<current.retry))) return fallback();
    }
    if(encoded.empty())if(auto status=missing_status(cache_id)){
        auto& e=map_[key];e.used=++clock_;e.failed=true;e.status=*status;e.attempts=0;
        e.retry=missing_.at(cache_id).until;trim_records();return 0;
    }
    // An off-screen request refused by the worker budget needs no cache entry.
    if(pending_>=parallel_) return fallback();
    const bool disk_request=!disk_.empty()&&encoded.empty();
    if(disk_request&&(pending_disk_ids_.contains(cache_id)||disk_prefetch_id_==cache_id))return fallback();
    if(disk_request)pending_disk_ids_.insert(cache_id);
    Entry& e=map_[key];
    e.used=++clock_;
    e.failed=false; ++e.attempts;
    ++pending_;
    e.loading = true;
    net::IHttpClient* http = &http_;  // not `this`: the cache may be destroyed while a worker runs
    struct Loaded {net::HttpResponse response;IRenderer::PreparedImage image;bool prepared=false,preview=false;size_t bytes=0;};
    const auto decoder=r_.image_decoder();
    exec_.async<Loaded>(
        [http,url,cache_id,redirects,max_side,decoder,disk=disk_,encoded=std::string(encoded),headers=std::move(headers)]() mutable {
            net::HttpRequest rq;rq.url=url;rq.timeout_ms=12000;rq.follow_redirects=redirects&&!url.starts_with("https://discover.provider.plex.tv/");rq.max_body_bytes=12*1024*1024;rq.headers=headers;rq.https_only=!headers.empty()&&url.starts_with("https://");
            const bool preview=url.find("/indexes/sd/")!=std::string::npos||url.find("/indexes/sd?")!=std::string::npos||url.find("/indexes/hd/")!=std::string::npos||url.find("/indexes/hd?")!=std::string::npos||url.find("/chapterImages/")!=std::string::npos||url.find("/chapter/")!=std::string::npos;
            if(preview){rq.follow_redirects=false;rq.headers.emplace_back("Accept","image/jpeg,image/png,*/*");rq.timeout_ms=5000;}
            Loaded out;out.preview=preview;
            if(!encoded.empty())out.response={200,std::move(encoded),{}};
            else {auto cached=read_disk(disk,cache_id);if(!cached.empty())out.response={200,std::move(cached),{}};else {out.response=http->send(rq);if(out.response.ok())write_disk(disk,cache_id,out.response.body);}}
            out.bytes=out.response.body.size();
            if(out.response.ok()&&decoder){out.prepared=true;out.image=decoder(reinterpret_cast<const uint8_t*>(out.response.body.data()),out.response.body.size(),max_side);if(!out.image)remove_disk(disk,cache_id);std::string{}.swap(out.response.body);}
            return out;
        },
        [this,key,max_side,cache_id,disk_request](Loaded loaded){
            if(disk_request)pending_disk_ids_.erase(cache_id);
            Entry& en=map_[key];en.loading=false;en.status=loaded.response.status;--pending_;
            int tex=0;
            if(loaded.response.ok())tex=loaded.prepared?r_.upload_image(loaded.image):r_.create_texture_sized(reinterpret_cast<const uint8_t*>(loaded.response.body.data()),loaded.response.body.size(),max_side);
            if (tex) {
                en.bytes=r_.texture_bytes(tex);
                if(en.bytes>max_bytes_){r_.destroy_texture(tex);en.bytes=0;en.failed=true;en.attempts=3;trim_records();return;}
                bytes_+=en.bytes;++textures_;en.attempts=0;en.tex=tex;en.used=++clock_;evict(key);
            }
            else {
                if(loaded.preview&&en.attempts==1)WLOG_W("seek preview image: HTTP %d, %zu bytes, %s",loaded.response.status,loaded.bytes,
                    !loaded.response.ok()?"request failed":loaded.prepared&&!loaded.image?"decode failed":"texture creation failed");
                en.failed=true;
                if(en.status==404||en.status==410){remember_missing(cache_id,*en.status);en.attempts=0;en.retry=missing_.at(cache_id).until;}
                else if(!loaded.response.ok()&&(en.status==0||en.status==408||en.status==429||
                         (en.status>=500&&en.status<600))&&en.attempts>=3){
                    en.attempts=0;
                    en.retry=std::chrono::steady_clock::now()+std::chrono::minutes(5);
                }else en.retry=std::chrono::steady_clock::now()+std::chrono::seconds(5*en.attempts);
            }
            trim_records();
        },
        life_);
    return fallback();
}

void ImageCache::trim_records(){
    // Bound negative-cache records too, without discarding in-flight callbacks.
    constexpr size_t negative_budget=512;
    while(map_.size()>textures_+pending_+negative_budget){
        auto victim=map_.end();
        for(auto it=map_.begin();it!=map_.end();++it)
            if(!it->second.tex&&!it->second.loading&&(victim==map_.end()||it->second.used<victim->second.used))victim=it;
        if(victim==map_.end())break;
        map_.erase(victim);
    }
}

void ImageCache::evict(const std::string& keep) {
    while (texture_count() > max_ || bytes_ > max_bytes_) {
        auto victim = map_.end();
        for (auto it = map_.begin(); it != map_.end(); ++it)
            if (it->second.tex && it->first != keep && (victim == map_.end() || it->second.used < victim->second.used)) victim = it;
        if (victim == map_.end()) return;
        r_.destroy_texture(victim->second.tex);
        bytes_-=victim->second.bytes;--textures_;
        map_.erase(victim); // can be fetched again if needed, without retaining its URL
    }
}

}  // namespace ui
