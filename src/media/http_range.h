// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
namespace media {
// Bounded, seekable progressive HTTP(S) source. Single owner thread.
// The caller supplies a trusted local/server playback URL, never relay input.
class HttpRange {
public:
    HttpRange();
    ~HttpRange();
    HttpRange(const HttpRange&)=delete;
    HttpRange& operator=(const HttpRange&)=delete;
    bool open(const std::string& url, std::function<bool()> cancel={});
    int read(unsigned char* buffer,int size); // positive bytes, 0 EOF, -1 failure
    bool seek(int64_t absolute);
    int64_t size() const;
    int64_t tell() const;
    const std::string& error() const;
    bool transient_failure() const;
private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};
}
