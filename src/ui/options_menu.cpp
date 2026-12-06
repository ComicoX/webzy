#include "ui/options_menu.h"

#include <algorithm>

#include "ui/theme.h"
#include "ui/widgets.h"

namespace ui {

namespace {
constexpr int kX = 200, kY = 140, kW = 1520, kH = 800, kColW = 450, kColGap = 40, kRowH = 62, kVisible = 10;
}

void OptionsMenu::open(const Columns& cols, int column) {
    cols_ = cols;
    footer_.clear();footer_focus_=false;
    for (int c = 0; c < 3; ++c) {
        idx_[c] = 0;
        for (size_t i = 0; i < cols_[c].size(); ++i) if (cols_[c][i].current) { idx_[c] = static_cast<int>(i); break; }
    }
    single_ = column >= 0 && column < 3 ? column : -1;
    col_ = single_ < 0 ? 0 : single_;
    open_ = true;
    marquee_id_=-1;
}

bool OptionsMenu::on_key(Key k, int* col, int* value) {
    auto clamp_idx = [&](int c) { idx_[c] = std::min(idx_[c], std::max(0, static_cast<int>(cols_[c].size()) - 1)); };
    if(footer_focus_){
        if(k==Key::Back)open_=false;
        else if(k==Key::Up||k==Key::Left)footer_focus_=false;
        else if(k==Key::Ok){*col=3;*value=0;open_=false;return true;}
        return false;
    }
    switch (k) {
        case Key::Left: if (single_ < 0 && col_ > 0) { --col_; clamp_idx(col_); } break;
        case Key::Right: if (single_ < 0 && col_ < 2) { ++col_; clamp_idx(col_); } else if(!footer_.empty())footer_focus_=true; break;
        case Key::Up: idx_[col_] = std::max(0, idx_[col_] - 1); break;
        case Key::Down: if(!footer_.empty()&&idx_[col_]+1>=static_cast<int>(cols_[col_].size()))footer_focus_=true;else idx_[col_] = std::min(idx_[col_] + 1, std::max(0, static_cast<int>(cols_[col_].size()) - 1)); break;
        case Key::Back: open_ = false; break;
        case Key::Ok:
            if (idx_[col_] < static_cast<int>(cols_[col_].size())) { *col = col_; *value = cols_[col_][idx_[col_]].value; open_ = false; return true; }
            break;
        default: break;
    }
    return false;
}

void OptionsMenu::hover(int id) {
    if(id==300&&!footer_.empty()){footer_focus_=true;return;}
    if (id < 0 || id >= 300) return;
    if(single_ >= 0 && id / 100 != single_) return;
    footer_focus_=false;col_ = id / 100;
    if(id % 100 < static_cast<int>(cols_[col_].size())) idx_[col_] = id % 100;
}

bool OptionsMenu::choose_hit(int id, int* col, int* value) {
    if(id==300&&!footer_.empty()){hover(id);return on_key(Key::Ok,col,value);}
    if (id < 0 || id >= 300 || (single_ >= 0 && id / 100 != single_) || id % 100 >= static_cast<int>(cols_[id/100].size())) return false;
    hover(id);
    return on_key(Key::Ok, col, value);
}

bool OptionsMenu::inside(int x, int y) const {
    const int px=single_>=0?1080:kX, pw=single_>=0?760:kW;
    return x>=px&&x<=px+pw&&y>=kY&&y<=kY+kH;
}

void OptionsMenu::draw(IRenderer& r, const std::function<void(Rect, int)>& add_hit) const {
    if (!open_) return;
    const int px=single_>=0?1080:kX, pw=single_>=0?760:kW;
    r.fill_rect({0,0,kScreenW,kScreenH},{0,0,0,static_cast<uint8_t>(single_>=0?90:165)});
    r.fill_round_rect({px+5,kY+9,pw,kH},22,theme::kShadow);
    r.fill_round_rect({px,kY,pw,kH},22,theme::kPanel);
    r.fill_rect({px+30,kY+79,pw-60,2},theme::kPanelLight);
    for (int c = 0; c < 3; ++c) {
        if(single_ >= 0 && c != single_) continue;
        const int cx = single_ >= 0 ? px + 40 : kX + 40 + c * (kColW + kColGap);
        const int width = single_ >= 0 ? pw - 80 : kColW;
        r.draw_text(titles_[c], cx, kY + 28, 34, c == col_&&!footer_focus_ ? theme::kAccent : theme::kTextDim);
        const auto& list = cols_[c];
        if (list.empty()) { r.draw_text("Not available", cx, kY + 100, 28, theme::kTextDim); continue; }
        const int idx = idx_[c];
        const int first = std::max(0, std::min(idx - kVisible / 2, static_cast<int>(list.size()) - kVisible));
        if(c==0&&titles_[c]=="Quality"&&int(list.size())>kVisible){
            const int track=kVisible*kRowH-6;
            const int thumb=std::max(30,track*kVisible/int(list.size()));
            r.fill_round_rect({cx+width-4,kY+90,5,track},2,theme::kPanelLight);
            r.fill_round_rect({cx+width-4,kY+90+(track-thumb)*first/(int(list.size())-kVisible),5,thumb},2,theme::kTextDim);
        }
        for (int i = first; i < std::min(static_cast<int>(list.size()), first + kVisible) && i < 100; ++i) {
            const Rect rc{cx - 10, kY + 90 + (i - first) * kRowH, width, kRowH - 6};
            const bool foc = !footer_focus_&&c == col_ && i == idx;
            if (foc) r.fill_round_rect(rc, 14, theme::kAccent);
            else if (list[i].current) r.fill_round_rect(rc, 14, theme::kPanelLight);
            const std::string label=(list[i].current ? "* " : "  ") + list[i].label;
            const auto ink=foc?theme::kAccentText:theme::kText;
            const int excess=r.text_width(label,28)-(width-28);
            if(foc && excess>0){
                const auto now=std::chrono::steady_clock::now();
                if(marquee_id_!=c*100+i){marquee_id_=c*100+i;marquee_start_=now;}
                const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(now-marquee_start_).count();
                const int travel=std::max(1,excess*20); // 50 logical px/s
                const auto phase=ms%(2LL*travel+2400);
                const int offset=phase<1200?0:phase<1200+travel?int((phase-1200)/20):phase<2400+travel?excess:std::max(0,excess-int((phase-2400-travel)/20));
                r.draw_marquee(label,{rc.x+14,rc.y+12,width-28,rc.h-12},28,ink,offset);
            }else{if(foc)marquee_id_=-1;r.draw_text(label,rc.x+14,rc.y+12,28,ink,Align::Left,width-28);}
            add_hit(rc, c * 100 + i);
        }
    }
    if(!footer_.empty()){
        Rect footer{px+30,kY+kH-76,single_>=0?pw-60:700,56};
        r.fill_round_rect(footer,14,footer_focus_?theme::kAccent:theme::kPanelLight);
        r.draw_text(footer_,footer.x+20,footer.y+12,27,footer_focus_?theme::kAccentText:theme::kText,Align::Left,footer.w-40);
        add_hit(footer,300);
        if(single_<0)r.draw_text("Back: close",px+pw-40,kY+kH-52,26,theme::kTextDim,Align::Right);
    }else r.draw_text("Back: close", px + pw - 40, kY + kH - 52, 26, theme::kTextDim, Align::Right);
}

}  // namespace ui
