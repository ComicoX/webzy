// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "playback/playback_engine.h"
#include <memory>
#include <string_view>
namespace media {
// Main-thread owned styled subtitle renderer. The private ARM facade is built from the
// pinned PlxNative stack; Linux desktop can also use the versioned system libass ABI.
class AssOverlay {
public:
    AssOverlay();
    ~AssOverlay();
    AssOverlay(const AssOverlay&)=delete;
    AssOverlay& operator=(const AssOverlay&)=delete;
    bool available();
    bool load(std::string_view data,bool script,const std::vector<webzy::SubtitleFont>& fonts={});
    bool chunk(std::string_view data,int64_t start_ms,int64_t duration_ms);
    void reset();
    bool loaded()const;
    std::shared_ptr<const webzy::SubtitleBitmap> render(int64_t ms,int storage_w,int storage_h);
private:
    struct Impl;std::unique_ptr<Impl> p_;
};
}
