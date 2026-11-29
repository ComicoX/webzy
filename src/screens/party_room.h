#pragma once
#include "ui/screen.h"
namespace screens {
class PartyRoomScreen final : public ui::Screen {
public:
    using Screen::Screen;
    void on_enter() override;
    void on_key(ui::Key) override;
    void update(int) override;
    void draw(ui::IRenderer&) override;
    void focus_hit(int id) override { focus_=id; }
private:
    struct Action { std::string label; std::function<void()> run; };
    std::vector<Action> actions();
    std::string code_, relay_, last_ref_;
    int focus_=0;
    int64_t last_epoch_=-1;
    bool entering_=false, open_requested_=false, choice_pending_=false, host_focus_set_=false;
};
}
