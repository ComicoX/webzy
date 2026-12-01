// D-pad focus model, independent of rendering. Grid of focusable cells; clamps at edges
// (TV convention: no wrap unless a screen opts in).
#pragma once
#include <algorithm>

namespace ui {

enum class Dir { Left, Right, Up, Down };

class FocusGrid {
public:
    FocusGrid(int cols, int count) : cols_(cols), count_(count) {}
    int index() const { return idx_; }
    int cols() const { return cols_; }
    void set_columns(int cols) { cols_ = std::max(1,cols); }
    int count() const { return count_; }
    int row() const { return cols_ ? idx_ / cols_ : 0; }
    void set_count(int n) { count_ = n; if (idx_ >= count_) idx_ = count_ > 0 ? count_ - 1 : 0; }
    void set_index(int i) { idx_ = count_ > 0 ? std::clamp(i, 0, count_ - 1) : 0; }
    void move(Dir d) {
        if (count_ == 0) return;
        const int row = idx_ / cols_, col = idx_ % cols_;
        int n = idx_;
        switch (d) {
            case Dir::Left:  if (col > 0) n = idx_ - 1; break;
            case Dir::Right: if (col < cols_ - 1 && idx_ + 1 < count_) n = idx_ + 1; break;
            case Dir::Up:    if (row > 0) n = idx_ - cols_; break;
            case Dir::Down:
                if (idx_ + cols_ < count_) n = idx_ + cols_;
                else if ((row + 1) * cols_ < count_) n = count_ - 1;
                break;
        }
        idx_ = std::clamp(n, 0, count_ - 1);
    }
private:
    int cols_, count_, idx_ = 0;
};

}  // namespace ui
