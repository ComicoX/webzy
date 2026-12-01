// Synthetic cache bookkeeping workload, independent of SDL, libmpv, Plex and network latency.
// Compile against any source baseline: c++ -O2 -std=c++20 -pthread -Isrc -Itests
// tools/benchmark-artwork-cache.cpp src/ui/image_cache.cpp src/util/log.cpp -o /tmp/webzy-artwork-benchmark
#include "ui/image_cache.h"
#include "null_renderer.h"
#include <chrono>
#include <iostream>

namespace {
struct Http final : net::IHttpClient {
    net::HttpResponse send(const net::HttpRequest&) override { return {200,"DATA",{}}; }
};
struct Renderer final : NullRenderer {
    size_t texture_bytes(int) const override { return 64; }
};
}
int main() {
    Http http;
    Renderer renderer;
    util::Executor executor(0);
    ui::ImageCache cache(executor,http,renderer,160,160*64);
    const auto start=std::chrono::steady_clock::now();
    for(int i=0;i<20000;++i) {
        cache.get("http://test/library/artwork/"+std::to_string(i)+"?token=synthetic");
        executor.drain_main();
    }
    std::cout << std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count()
              << " sec, " << cache.texture_count() << " resident textures\n";
}
