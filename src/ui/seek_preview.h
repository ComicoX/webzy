#pragma once
#include <algorithm>
#include <cstdint>
#include <optional>
#include "ui/input.h"
namespace ui {
class SeekPreview {
public:
    static bool is_seek(Key k) { return k==Key::Left || k==Key::Right || k==Key::Forward || k==Key::Rewind; }
    void press(Key k, int64_t base, int64_t lo, int64_t hi) {
        bool first=!target_;
        if(first || key_!=k || elapsed_>=100) {
            target_=std::clamp(target_.value_or(base)+(k==Key::Left||k==Key::Rewind?-10000:30000),lo,std::max(lo,hi));
            elapsed_=0;
        }
        key_=k;
    }
    std::optional<int64_t> target() const { return target_; }
    std::optional<int64_t> release(Key k) { return k==key_?take():std::nullopt; }
    std::optional<int64_t> tick(int ms) {
        if(!target_)return {};
        elapsed_+=std::clamp(ms,0,1000); 
        return std::nullopt;
    }
    void cancel(){target_.reset();key_=Key::None;elapsed_=0;}
private:
    std::optional<int64_t> take(){auto t=target_;cancel();return t;}
    std::optional<int64_t> target_;
    Key key_=Key::None;
    int elapsed_=0;
};
}
