#include "platform/webos_input.h"
#include <cstring>

namespace platform {
namespace {
uint32_t word(const unsigned char* p) { uint32_t v; std::memcpy(&v,p,sizeof v); return v; }
constexpr uint32_t sc(uint32_t n) { return n | (1u<<30); }
}
RemoteKey decode_remote_key(const void* bytes,size_t size,KeyLayout layout) {
    RemoteKey out;
    if (!bytes || size < 28) return out;
    const auto* p=static_cast<const unsigned char*>(bytes);
    if(word(p)!=0x300 && word(p)!=0x301) return out;
    out.released=word(p)==0x301;
    const bool lg=layout==KeyLayout::Lg;
    out.scancode=word(p+(lg?20:16)); out.sym=word(p+(lg?24:20));
    const uint32_t state=lg?word(p+16):static_cast<uint32_t>(p[12])|(static_cast<uint32_t>(p[13])<<8);
    if(!out.released && (state&0xff)!=1) return out;
    out.repeat=!out.released && (state&0x100)!=0;
    using ui::Key;
    // LG private scancodes, measured in PlxNative docs/remote-keys.md.
    if(lg) switch(out.scancode){
        // SDL-webOS include/SDL_scancode.h: WEBOS_CH_UP/DOWN and GUIDE.
        // Delivery to the application is firmware-dependent.
        case 480: out.key=Key::ChannelUp; break;
        case 481: out.key=Key::ChannelDown; break;
        case 495: out.key=Key::Guide; break;
        case 482: out.key=Key::Back; break;
        case 451: out.key=Key::Forward; break;
        case 452: out.key=Key::Rewind; break;
        case 261: out.key=Key::PlayPause; break;
        case 486: out.key=Key::Red; break;
        case 487: out.key=Key::Green; break;
        case 488: out.key=Key::Yellow; break;
        case 489: out.key=Key::Blue; break;
        case 505: out.exit=true; break;
        // Separate Play/Pause keys intentionally not mapped to a toggle.
        default: break;
    }
    if(out.key==Key::None&&!out.exit) switch(out.sym){
        case sc(80): out.key=Key::Left; break;
        case sc(79): out.key=Key::Right; break;
        case sc(82): out.key=Key::Up; break;
        case sc(81): out.key=Key::Down; break;
        case 13: case sc(88): out.key=Key::Ok; break;
        case 27: case 8: case sc(270): out.key=Key::Back; break;
        case 32: case 'p': case sc(261): out.key=Key::PlayPause; break;
        case ',': case sc(285): out.key=Key::Rewind; break;
        case '.': case sc(286): out.key=Key::Forward; break;
        case sc(58): out.key=Key::Red; break;
        case sc(59): out.key=Key::Green; break;
        case sc(60): out.key=Key::Yellow; break;
        case sc(61): out.key=Key::Blue; break;
        case 'g': out.key=Key::Guide; break;
        default: break;
    }
    if(out.released) out.exit=false;
    if(out.repeat){
        // Allow held directional/seek keys, never duplicate actions like room creation.
        switch(out.key){case Key::Left:case Key::Right:case Key::Up:case Key::Down:case Key::Rewind:case Key::Forward:break;default:out.key=Key::None;break;}
        out.exit=false;
    }
    return out;
}
}
