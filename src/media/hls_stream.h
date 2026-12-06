// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <cstdint>
#include <memory>
#include <string>
namespace media {
// Plex MPEG-TS HLS, bounded complete segments, no redirects or cross-origin requests.
// Nonseekable byte reader; an explicit retained media sequence may be selected on open.
class HlsStream {
public:
    HlsStream(); ~HlsStream();
    bool open(const std::string& url,std::function<bool()> cancel={},int64_t sequence=-1);
    int read(unsigned char* dst,int size); // bytes, 0 EOF, -1 failure
    const std::string& error() const;
    bool transient_failure() const;
private:
    struct Impl; std::unique_ptr<Impl> p_;
};
}
