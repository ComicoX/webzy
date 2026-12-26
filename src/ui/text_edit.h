// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include "util/utf8.h"

namespace ui {
// Search queries, playlist titles and bookmark names share a 160-byte limit.
inline void edit_text(std::string& draft, std::string_view input) {
    constexpr size_t limit = 160;
    while (!input.empty()) {
        uint32_t cp;
        const auto bytes = util::read_utf8(input, cp);
        if (!bytes) return;
        if (cp == '\b' && !draft.empty()) {
            size_t start = draft.size() - 1;
            while (start && (static_cast<unsigned char>(draft[start]) & 0xc0) == 0x80) --start;
            draft.erase(start);
        } else if (cp >= 32 && cp != 127) {
            if (draft.size() + bytes > limit) return;
            draft.append(input.substr(0, bytes));
        }
        input.remove_prefix(bytes);
    }
}
}  // namespace ui
