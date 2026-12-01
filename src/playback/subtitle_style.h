// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace webzy {
// Values are bounded indexes or numeric preferences, never user-supplied backend commands.
struct SubtitleStyle {
    int font=0; // Default, serif, monospace
    bool bold=false;
    int color=0, background=0;
    int opacity=40; // percentage
    int outline=2, shadow=1;
    int position=0; // bottom, middle, top
    int offset=0; // additional inward margin, in percent of height
    bool respect_ass=true;
    bool operator==(const SubtitleStyle&) const = default;
};
inline SubtitleStyle normalize_subtitle_style(SubtitleStyle s){
    s.font=std::clamp(s.font,0,2);s.color=std::clamp(s.color,0,4);s.background=std::clamp(s.background,0,2);
    s.opacity=std::clamp(s.opacity,0,100);s.outline=std::clamp(s.outline,0,4);s.shadow=std::clamp(s.shadow,0,4);
    s.position=std::clamp(s.position,0,2);s.offset=std::clamp(s.offset,0,20);return s;
}
inline constexpr std::array<uint32_t,5> subtitle_colors={0xffffff,0xffdb55,0x83deff,0xa5efaa,0x000000};
inline constexpr std::array<uint32_t,3> subtitle_backgrounds={0x000000,0x242830,0xffffff};
}
