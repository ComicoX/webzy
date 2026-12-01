#include <algorithm>

#include "screens/screens.h"
#include "plex/catalog_identity.h"
#include "plex/artwork.h"
#include "ui/widgets.h"

namespace screens {
using namespace ui;

namespace {
constexpr int kKeyW = 84, kKeyGap = 8, kKbX = kMargin, kKbY = 300;
constexpr int kResRowH = 112;
}  // namespace

std::string SearchScreen::key_label(int i) {
    static const std::string chars = "abcdefghijklmnopqrstuvwxyz0123456789";
    if (i < 36) return std::string(1, chars[i]);
    return i == 36 ? "SPC" : (i == 37 ? "DEL" : "CLR");
}

void SearchScreen::changed(){
    if(search_cancel_)search_cancel_->store(true);
    ++seq_;pending_ms_=600;results_.clear();remote_.clear();local_.clear();cloud_.clear();result_idx_=0;error_.clear();searching_=!query_.empty();if(keyboard_visible())in_results_=false;
}
void SearchScreen::on_text(const std::string& text){
    auto before=query_;
    for(unsigned char c:text){if(c=='\b'){if(!query_.empty()){do{auto b=static_cast<unsigned char>(query_.back());query_.pop_back();if((b&0xc0)!=0x80)break;}while(!query_.empty());}}else if(c>=32&&c!=127&&query_.size()<160)query_+=char(c);}
    if(before!=query_)changed();
}
void SearchScreen::merge_results(){
    results_=local_;remote_.assign(local_.size(),false);
    for (const auto& it : cloud_) {
        bool duplicate = std::any_of(local_.begin(), local_.end(), [&](const auto& other) {
            return plex::same_catalog_identity(it, other);
        });
        if (!duplicate) { results_.push_back(it); remote_.push_back(true); }
    }
    result_idx_=std::clamp(result_idx_,0,std::max(0,int(results_.size())-1));searching_=local_pending_||cloud_pending_;
}
void SearchScreen::run_search(){
    pending_ms_=-1;const unsigned my=seq_;if(query_.empty()){searching_=false;return;}
    search_cancel_=std::make_shared<std::atomic_bool>(false);
    auto cancelled=[flag=search_cancel_]{return flag->load();};
    auto srv=ctx_.catalog();auto tv=ctx_.tv;auto token=ctx_.auth.token;auto q=query_;local_pending_=bool(srv);cloud_pending_=ctx_.supports(provider::Capability::Discover);
    if(srv)ctx_.exec.async<util::Result<std::vector<plex::Hub>>>([srv,q,cancelled]{if(cancelled())return util::Result<std::vector<plex::Hub>>::fail("Cancelled");return srv->search(q,20,cancelled); },[this,my,srv](auto r){if(my!=seq_||!ctx_.providers.current(srv))return;local_pending_=false;if(r){for(auto& h:*r)for(auto& i:h.items)if(i.type=="movie"||i.type=="show"||i.type=="episode")local_.push_back(std::move(i));}else error_=r.error;merge_results();},life_);
    if(cloud_pending_)ctx_.exec.async<util::Result<std::vector<plex::MediaItem>>>([tv,token,q,cancelled]()mutable{if(cancelled())return util::Result<std::vector<plex::MediaItem>>::fail("Cancelled");return tv.cloud_search(token,q,cancelled); },[this,my](auto r){if(my!=seq_)return;cloud_pending_=false;if(r)cloud_=std::move(*r);else error_="Discover search unavailable";merge_results();},life_);
    if(!local_pending_&&!cloud_pending_)merge_results();
}

void SearchScreen::focus_hit(int id) {
    if (id >= 1000) { if (id - 1000 < static_cast<int>(results_.size())) { in_results_ = true; result_idx_ = id - 1000; } }
    else if (id < kKeyCount) { in_results_ = false; keys_.set_index(id); }
}

void SearchScreen::update(int dt_ms) {
    if (pending_ms_ >= 0) { pending_ms_ -= dt_ms; if (pending_ms_ < 0) run_search(); }
}

void SearchScreen::on_key(Key k) {
    if (k == Key::Back) { ctx_.nav.pop(); return; }
    if(k==Key::Green){if(pending_ms_>=0){run_search();in_results_=!keyboard_visible();return;}if(!in_results_){in_results_=!results_.empty()||!keyboard_visible();return;}k=Key::Ok;}
    if (!keyboard_visible()) in_results_=true;
    if (in_results_) {
        if (k == Key::Up) result_idx_ = std::max(0, result_idx_ - 1);
        else if (k == Key::Down) result_idx_ = std::max(0,std::min(static_cast<int>(results_.size()) - 1, result_idx_ + 1));
        else if (k == Key::Left && keyboard_visible()) in_results_ = false;
        else if (k == Key::Ok && result_idx_ >=0 && result_idx_ < static_cast<int>(results_.size())) {
            if(remote_[result_idx_])ctx_.nav.push(std::make_unique<CatalogScreen>(ctx_,results_[result_idx_]));else ctx_.nav.push(std::make_unique<DetailScreen>(ctx_, results_[result_idx_]));
        }
        return;
    }
    switch (k) {
        case Key::Left: keys_.move(Dir::Left); break;
        case Key::Up: keys_.move(Dir::Up); break;
        case Key::Down: keys_.move(Dir::Down); break;
        case Key::Right:
            if ((keys_.index() % kCols == kCols - 1 || keys_.index() == kKeyCount - 1) && !results_.empty()) in_results_ = true;
            else keys_.move(Dir::Right);
            break;
        case Key::Ok: {
            const int i = keys_.index();
            const std::string before = query_;
            if (i < 36) { if (query_.size() < 40) query_ += key_label(i); }
            else if (i == 36) { if (!query_.empty() && query_.back() != ' ') query_ += ' '; }
            else if (i == 37) { on_text("\b"); return; }
            else query_.clear();
            if (query_ != before) changed();  // wait for a pause in typing
            break;
        }
        default: break;
    }
}

void SearchScreen::draw(IRenderer& r) {
    draw_background(r);
    draw_header(r, "Search");
    const int kResX=keyboard_visible()?1100:kMargin;
    const int kResY=keyboard_visible()?220:340;
    const int kResVisible=keyboard_visible()?7:6;
    const int kbw = keyboard_visible()?kCols*kKeyW+(kCols-1)*kKeyGap:kScreenW-2*kMargin;
    r.fill_round_rect({kKbX, 170, kbw, 88}, 18, theme::kPanelLight);
    r.draw_text(query_.empty() ? "Type to search" : query_, kKbX + 28, 190, 40, query_.empty() ? theme::kTextDim : theme::kText, Align::Left, kbw - 48);
    if(keyboard_visible())for (int i = 0; i < kKeyCount; ++i) {
        const Rect rc{kKbX + (i % kCols) * (kKeyW + kKeyGap), kKbY + (i / kCols) * (kKeyW + kKeyGap), kKeyW, kKeyW};
        draw_button(r, rc, key_label(i), !in_results_ && i == keys_.index());
        add_hit(rc, i);
    }
    if (results_.empty()) {
        const char* msg = searching_ ? "Searching..." : (!error_.empty() ? error_.c_str() : (query_.empty() ? "" : "No results"));
        r.draw_text(msg, kResX, kResY + 20, 32, theme::kTextDim, Align::Left, kScreenW - kResX - kMargin);
        return;
    }
    r.draw_text(std::to_string(results_.size()) + " results",kResX,kResY-48,26,theme::kTextDim);
    const int first = std::max(0, std::min(result_idx_ - kResVisible + 1, static_cast<int>(results_.size()) - kResVisible));
    for (int i = first; i < std::min(first + kResVisible, static_cast<int>(results_.size())); ++i) {
        const auto& it = results_[i];
        const int y = kResY + (i - first) * kResRowH;
        const bool foc = (in_results_||!keyboard_visible()) && i == result_idx_;
        r.fill_round_rect({kResX, y, kScreenW-kResX-kMargin, kResRowH-10},12,foc?theme::kText:theme::kPanel);
        add_hit({kResX, y, kScreenW - kResX - kMargin, kResRowH - 10}, 1000 + i);
        const auto path=it.card_image();
        const int tex = remote_[i]?ctx_.images.get(plex::cloud_artwork(path,ctx_.auth.token),256):ctx_.artwork(it,path,120,180,256);
        if (tex) r.draw_texture_cover(tex, {kResX + 10, y + 5, 60, 90});
        else r.fill_rect({kResX + 10, y + 5, 60, 90}, theme::kPanelLight);
        r.draw_text(item_title(it), kResX + 90, y + 14, 32, foc ? theme::kAccentText : theme::kText, Align::Left, kScreenW-kResX-120-kMargin);
        r.draw_text((remote_[i]?"Discover · ":"Library · ")+item_subtitle(it), kResX + 90, y + 54, 26, foc ? theme::kAccentText : theme::kTextDim, Align::Left, kScreenW-kResX-120-kMargin);
    }
}

}  // namespace screens
