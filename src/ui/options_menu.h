// The in-player options panel: three columns (Quality / Audio / Subtitles) shared by the movie
// player and the live-TV player. It only handles presentation and selection; the owning screen
// decides what a selection means.
#pragma once
#include <array>
#include <chrono>
#include <functional>
#include <string>
#include <vector>

#include "ui/input.h"
#include "ui/renderer.h"

namespace ui {

class OptionsMenu {
public:
    struct Entry { std::string label; int value = 0; bool current = false; };
    using Columns = std::array<std::vector<Entry>, 3>;

    void open(const Columns& cols, int column = -1);   // the cursor starts on each column's current entry
    void set_titles(std::array<std::string,3> titles){titles_=std::move(titles);}
    // Optional footer action (column 3, value 0) without changing the existing three-column layout.
    void set_footer(std::string label) {footer_=std::move(label);footer_focus_=false;}
    void focus_footer() {if(!footer_.empty())footer_focus_=true;}
    void close() { open_ = false; }
    bool is_open() const { return open_; }

    // Keys while open. Returns true when an entry was chosen (col and value are filled).
    bool on_key(Key k, int* col, int* value);
    void hover(int hit_id);                                  // pointer moved over entry `hit_id`
    bool choose_hit(int hit_id, int* col, int* value);       // pointer click on entry `hit_id`
    bool inside(int x, int y) const;                        // inside the panel (clicks outside close it)

    void draw(IRenderer& r, const std::function<void(Rect, int)>& add_hit) const;

private:
    bool open_ = false;
    std::string footer_;
    bool footer_focus_=false;
    int col_ = 0;
    int single_ = -1;
    std::array<int, 3> idx_{{0, 0, 0}};
    Columns cols_;
    std::array<std::string,3> titles_{{"Quality","Audio","Subtitles"}};
    mutable int marquee_id_ = -1;
    mutable std::chrono::steady_clock::time_point marquee_start_{};
};

}  // namespace ui
