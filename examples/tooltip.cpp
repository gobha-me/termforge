// Non-modal contextual help for a real counter action. The help owns no
// reference to its anchor; input still goes through the ordinary FocusRing.

#include <algorithm>
#include <chrono>
#include <string>

#include "termforge/core/app.hpp"
#include "termforge/widgets/button.hpp"
#include "termforge/widgets/focus_ring.hpp"
#include "termforge/widgets/tooltip.hpp"

using namespace termforge;

class TooltipDemo final : public App {
 public:
  TooltipDemo() {
    set_mouse_mode(MouseMode::Motion);
    m_add.on_activate([this] {
      if (m_count < 999) ++m_count;
    });
    m_reset.on_activate([this] { m_count = 0; });
    m_ring.add(&m_add);
    m_ring.add(&m_reset);
    m_ring.focus(&m_reset);
  }

 protected:
  auto on_render(Screen& screen) -> void override {
    screen.clear();
    const int width = std::min(12, screen.cols());
    if (screen.rows() < 5 || width <= 0) {
      m_add.set_geometry({});
      m_reset.set_geometry({});
      m_help.set_geometry({});
      m_help.reset_transient();
      screen.write_text(0, 0, "Resize", theme::kFg, theme::kBg);
      return;
    }
    screen.write_text(0, 0, "Tab or hover for help | Esc quits",
                      theme::kFg, theme::kBg);
    m_add.set_geometry({0, 1, width, 1});
    m_reset.set_geometry({0, 3, width, 1});
    m_add.draw(screen);
    m_reset.draw(screen);
    screen.write_text(0, 4, "Total: " + std::to_string(m_count),
                      theme::kFg, theme::kBg);

    // Use VALUE geometry and focus, not a borrowed anchor pointer.
    m_help.set_geometry(m_add.rect());
    m_help.set_focused(m_ring.current() == &m_add);
    m_help.draw(screen);
  }

  auto on_tick(std::chrono::duration<double> dt) -> void override {
    tick_widgets(dt, {&m_add, &m_reset, &m_help});
  }

  auto on_event(const Event& ev) -> void override {
    // Observe even when the pointer misses the anchor. Buttons (not the
    // tooltip) retain their normal click, focus and keyboard behavior.
    m_help.on_event(ev);
    if (const auto* mouse = std::get_if<MouseEvent>(&ev)) {
      if (mouse->action() == MouseAction::Press)
        m_ring.focus_at(mouse->x, mouse->y);
      route_mouse(*mouse, {&m_add, &m_reset});
      return;
    }
    if (!m_ring.handle_key(ev)) App::on_event(ev);
  }

 private:
  int m_count{0};
  Button m_add{"Add"};
  Button m_reset{"Reset"};
  Tooltip m_help{"Add one to total (max 999)"};
  FocusRing m_ring;
};

auto main() -> int {
  TooltipDemo app;
  return app.run();
}
