#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace media {
// TV-only reference gain: +12 dB, bounded by the PCM peak limiter.
inline constexpr int kMaxPcmGain=800;
inline int native_audio_gain(int percent) { return 400+(std::clamp(percent,100,400)-100)*4/3; }
// S16LE stereo samples. Apply linear gain below a soft knee; compress louder peaks
// monotonically into the available headroom. No gain at unity. No integer overflow.
inline void apply_pcm_gain(std::vector<unsigned char>& bytes, int percent) {
    percent=std::clamp(percent,100,kMaxPcmGain);
    if(percent==100)return;
    constexpr int knee=24576, headroom=32767-knee;
    for(size_t i=0;i+1<bytes.size();i+=2){
        int sample=int(bytes[i])|(int(bytes[i+1])<<8);
        if(sample>=32768)sample-=65536;
        const int magnitude=(sample<0?-sample:sample)*percent/100;
        int level=magnitude;
        if(magnitude>knee){const int excess=magnitude-knee;level=knee+int(int64_t(headroom)*excess/(headroom+excess));}
        const int value=sample<0?-level:level;
        const auto encoded=static_cast<uint16_t>(value);
        bytes[i]=static_cast<unsigned char>(encoded&255);bytes[i+1]=static_cast<unsigned char>(encoded>>8);
    }
}
} // namespace media
