#pragma once
#include <string>
#include <optional>
#include <string_view>
#include <vector>

#include "ui/renderer.h"
#include "ui/theme.h"

namespace ui {

// Word-wraps to max_w; the last allowed line ends in "..." when text is cut.
std::vector<std::string> wrap_text(IRenderer& r, std::string_view text, int px, int max_w, int max_lines);
// Valid UTF-8 server notice; honor line breaks, bound line width and truncate at character boundaries.
std::vector<std::string> wrap_server_notice(IRenderer& r, std::string_view text, int px, int max_w, int max_lines);

struct CardBadge {
    bool watched = false;  // check mark
    int unwatched = 0;     // count of unwatched episodes (shows/seasons)
};

void draw_background(IRenderer& r);  // full-screen gradient
// Indeterminate startup indicator; never delay navigation to complete an animation.
void draw_startup(IRenderer& r, int logo, std::string_view status);

// Poster card: image (or placeholder), watch-progress bar, badges, focus ring, text below.
void draw_card(IRenderer& r, Rect rc, int texture, const std::string& title, const std::string& subtitle,
               bool focused, double progress = -1.0, CardBadge badge = {}, int image_radius = 0, bool acquisition_space = false, bool unavailable = false);
// 16:9 card with the title laid over a gradient at the bottom (Continue Watching, Live TV).
void draw_wide_card(IRenderer& r, Rect rc, int texture, const std::string& title, const std::string& subtitle,
                    bool focused, double progress = -1.0, CardBadge badge = {}, bool unavailable = false);
void draw_acquisition_bar(IRenderer&, Rect, std::optional<double> fraction, bool downloading);
void draw_button(IRenderer& r, Rect rc, const std::string& label, bool focused);   // pill
void draw_chip(IRenderer& r, Rect rc, const std::string& label, bool focused, bool selected);  // tab
void draw_header(IRenderer& r, const std::string& left, const std::string& right = {});
void draw_title_block(IRenderer& r, std::string_view title, Rect rc, int preferred_px);
void draw_list_surface(IRenderer& r, Rect rc, bool focused, bool selected = false);
void draw_scrollbar(IRenderer& r, Rect track, int total, int visible, int first);
void draw_panel(IRenderer& r, Rect rc);

}  // namespace ui
