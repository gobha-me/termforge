// TermForge example: clip and scroll application-owned child widgets.
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <variant>

#include "termforge/core/app.hpp"
#include "termforge/widgets/label.hpp"
#include "termforge/widgets/scroll_view.hpp"
#include "termforge/widgets/theme.hpp"

using namespace termforge;

class ScrollViewDemo final : public App {
 public:
  ScrollViewDemo() {
    std::array<ScrollViewItem, 12> items{};
    for (std::size_t row = 0; row < m_rows.size(); ++row) {
      m_rows[row].set_text("Row " + std::to_string(row + 1) +
                           "  (application-owned label)");
      items[row] = {&m_rows[row], {0, static_cast<int>(row) * 2, 36, 1}};
    }
    if (const auto registered = m_view.set_items(items); !registered)
      throw std::runtime_error(registered.error().message);

    set_mouse_mode(MouseMode::Drag);
  }

 protected:
  auto on_render(Screen& screen) -> void override {
    screen.clear();
    if (screen.cols() < 4 || screen.rows() < 4) {
      m_view.set_geometry({});
      m_view.draw(screen);
      screen.write_text(0, 0, "Resize", theme::kFg, theme::kBg);
      return;
    }

    screen.write_text(0, 0, "Wheel over rows or gaps | Esc quit",
                      theme::kFg, theme::kBg);
    m_view.set_geometry({0, 1, screen.cols(), screen.rows() - 2});
    m_view.draw(screen);
    screen.write_text(0, screen.rows() - 1,
                      "Content offset: " + std::to_string(m_view.offset()),
                      theme::kDim, theme::kBg);
  }

  auto on_event(const Event& event) -> void override {
    const auto* mouse = std::get_if<MouseEvent>(&event);
    const bool handled = mouse ? route_mouse(*mouse, {&m_view})
                               : m_view.on_event(event);
    if (handled) {
      request_render();
      return;
    }
    App::on_event(event);
  }

 private:
  // Declare the borrowed children first so they outlive the view.
  std::array<Label, 12> m_rows;
  ScrollView m_view;
};

auto main() -> int {
  ScrollViewDemo app;
  return app.run();
}
