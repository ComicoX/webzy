// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstddef>
#include <span>
#include <optional>
namespace media {
// Matroska and SUP demuxers deliver PGS segments without the SUP PG header.
// Only a well-formed zero-object PCS followed by END is an explicit clear.
struct PgsDisplay {
    int width=0,height=0;
    std::optional<int64_t> pts;
    bool pending=false,empty=false;
    struct Event { bool complete=false,clear=false; };
    Event inspect(std::span<const uint8_t> bytes,std::optional<int64_t> timestamp) {
        auto next=*this;
        Event event;
        while(!bytes.empty()) {
            if(bytes.size()<3){pending=false;return {};}
            const auto type=bytes[0];
            const size_t n=(size_t(bytes[1])<<8)|bytes[2];
            bytes=bytes.subspan(3);
            if(n>bytes.size()){pending=false;return {};}
            const auto segment=bytes.first(n);
            if(type==0x16) {
                if(n<11){pending=false;return {};}
                const int w=(int(segment[0])<<8)|segment[1];
                const int h=(int(segment[2])<<8)|segment[3];
                next.width=w>=160&&w<=8192&&h>=160&&h<=8192?w:0;
                next.height=next.width?h:0;
                next.pts=timestamp;
                next.pending=true;
                next.empty=segment[10]==0&&n==11;
            } else if(type==0x80) {
                if(n!=0){pending=false;return {};}
                if(next.pending){event={true,next.empty};next.pending=false;}
            }
            bytes=bytes.subspan(n);
        }
        *this=next;
        return event;
    }
};
}
