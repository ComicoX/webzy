#include "owp/room_code.h"

#include <cctype>
#include <cstdint>

namespace owp {
namespace {

bool is_separator(uint32_t cp) {
    switch (cp) {
        case 0x20: case 0x09: case 0x0A: case 0x0D: case 0xA0: case 0x2007: case 0x202F:
        case 0x2D: case 0x2212:
            return true;
        default:
            return cp >= 0x2010 && cp <= 0x2014;
    }
}

}  // namespace

// Strict UTF-8 decode (RFC 3629): rejects overlongs, surrogates, > U+10FFFF.
bool decode_utf8(std::string_view s, std::vector<uint32_t>& out) {
    size_t i = 0;
    while (i < s.size()) {
        const auto b0 = static_cast<uint8_t>(s[i]);
        uint32_t cp;
        size_t n;
        if (b0 < 0x80) { cp = b0; n = 1; }
        else if (b0 >= 0xC2 && b0 <= 0xDF) { cp = b0 & 0x1F; n = 2; }
        else if (b0 >= 0xE0 && b0 <= 0xEF) { cp = b0 & 0x0F; n = 3; }
        else if (b0 >= 0xF0 && b0 <= 0xF4) { cp = b0 & 0x07; n = 4; }
        else return false;
        if (i + n > s.size()) return false;
        for (size_t k = 1; k < n; ++k) {
            const auto b = static_cast<uint8_t>(s[i + k]);
            if ((b & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (b & 0x3F);
        }
        if ((n == 3 && cp < 0x800) || (n == 4 && (cp < 0x10000 || cp > 0x10FFFF))) return false;
        if (cp >= 0xD800 && cp <= 0xDFFF) return false;
        out.push_back(cp);
        i += n;
    }
    return true;
}


std::optional<std::string> normalize_code(std::string_view input) {
    std::vector<uint32_t> cps;
    if (!decode_utf8(input, cps)) return std::nullopt;
    std::string out;
    for (uint32_t cp : cps) {
        if (is_separator(cp)) continue;
        if (cp >= 'a' && cp <= 'z') cp -= 0x20;
        if (cp > 0x7F || kCodeAlphabet.find(static_cast<char>(cp)) == std::string_view::npos)
            return std::nullopt;
        out.push_back(static_cast<char>(cp));
        if (out.size() > 6) return std::nullopt;
    }
    if (out.size() != 6) return std::nullopt;
    return out;
}

std::optional<std::string> format_code(std::string_view input) {
    auto n = normalize_code(input);
    if (!n) return std::nullopt;
    return n->substr(0, 3) + "-" + n->substr(3);
}

std::optional<std::string> route_code(std::string_view code, const std::vector<RelayInfo>& relays) {
    if (code.empty()) return std::nullopt;
    const char first = static_cast<char>(std::toupper(static_cast<unsigned char>(code[0])));
    for (const auto& r : relays) {
        for (char p : r.prefixes)
            if (std::toupper(static_cast<unsigned char>(p)) == first) return r.id;
    }
    return std::nullopt;
}

}  // namespace owp
