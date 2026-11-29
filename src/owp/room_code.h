// Open Watch Party room codes and relay routing (SPEC.md §5.1, §5.4).
// Reference: openwatchparty sdk/dart/lib/src/codes.dart, conformance/vectors/code-routing.json
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace owp {

inline constexpr std::string_view kCodeAlphabet = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";

// Input is UTF-8 as typed or pasted. Strips the spec's separators, upper-cases ASCII a-z,
// and returns the 6-symbol code, or nullopt (invalid_code) if the result is not exactly 6
// alphabet symbols or the input is not valid UTF-8.
std::optional<std::string> normalize_code(std::string_view input);

// Strict RFC 3629 decode (rejects overlongs, surrogates, > U+10FFFF). false on invalid UTF-8.
bool decode_utf8(std::string_view s, std::vector<uint32_t>& out);

// "K7MQ2X" -> "K7M-Q2X"; nullopt if not a code.
std::optional<std::string> format_code(std::string_view input);

struct RelayInfo {
    std::string id;
    std::string prefixes;  // symbols that this relay owns for join routing
};

// Public-list routing: the relay whose prefixes contain the code's first symbol
// (case-insensitive). nullopt when none owns it (caller refreshes list once, then fails
// as room_not_found).
std::optional<std::string> route_code(std::string_view normalized_code,
                                      const std::vector<RelayInfo>& relays);

}  // namespace owp
