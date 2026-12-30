#include <algorithm>
#include <string>

#include "termforge/core/app.hpp"
#include "termforge/widgets/button.hpp"
#include "termforge/widgets/focus_ring.hpp"
#include "termforge/widgets/tooltip.hpp"

using namespace termforge;

class Counter final : public App {
 public:
  Counter() {
    set_mouse_mode(MouseMode::Motion);
    m_focus.add(&m_add);
    m_focus.add(&m_reset);
    m_add.on_activate([this] { ++m_count; });
    m_reset.on_activate([this] { m_count = 0; });
  }

 protected:
  auto on_event(const Event& event) -> void override {
    m_help.observe(event, now_steady());

    if (const auto* mouse = std::get_if<MouseEvent>(&event)) {
      if (mouse->action() == MouseAction::Press)
        m_focus.focus_at(mouse->x, mouse->y);
      route_mouse(*mouse, {&m_add, &m_reset});
    } else if (!m_focus.handle_key(event)) {
      if (const auto* key = std::get_if<KeyEvent>(&event);
          key && key->action == KeyAction::Press &&
          ((key->ch == U'q' && !key->ctrl && !key->alt) ||
           ((key->ch == U'c' || key->ch == U'C') && key->ctrl)))
        quit();
    }
    m_help.set_anchor_focused(m_focus.current() == &m_reset);
  }

  auto on_tick(std::chrono::duration<double> dt) -> void override {
    tick_widgets(dt, {&m_add, &m_reset});
    m_help.update(now_steady());
  }

  auto on_render(Screen& screen) -> void override {
    screen.clear();
    screen.write_text(0, 0, "Count: " + std::to_string(m_count), theme::kFg,
                      theme::kBg);
    screen.write_text(0, 1,
                      "Hover Reset or Tab to Reset and press F1. q quits.",
                      theme::kDim, theme::kBg);
    m_add.set_geometry({1, 3, std::clamp(screen.cols() - 1, 0, 8), 1});
    m_reset.set_geometry({10, 3, std::clamp(screen.cols() - 10, 0, 8), 1});
    m_add.draw(screen);
    m_reset.draw(screen);
    if (const auto* focused = m_focus.current();
        focused && !focused->rect().empty())
      screen.write_text(focused->rect().x - 1, focused->rect().y, ">",
                        theme::kFg, theme::kBg);
    m_help.set_anchor(m_reset.rect());
    m_help.draw(screen);
  }

 private:
  Button m_add{"Add"};
  Button m_reset{"Reset"};
  FocusRing m_focus;
  Tooltip m_help{"Set the count back to zero."};
  unsigned m_count{0};
};

auto main() -> int {
  Counter app;
  return app.run();
}
