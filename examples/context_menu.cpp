#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "termforge/core/app.hpp"
#include "termforge/widgets/context_menu.hpp"
#include "termforge/widgets/list_widget.hpp"

using namespace termforge;

class TaskList final : public App {
 public:
  TaskList() {
    set_mouse_mode(MouseMode::Motion);
    m_tasks.set_style(BorderStyle::Ascii);
    m_menu.set_style(BorderStyle::Ascii);
    refresh(0);
  }

 protected:
  auto on_event(const Event& event) -> void override {
    if (m_menu.on_event(event)) return;

    if (const auto* mouse = std::get_if<MouseEvent>(&event)) {
      if (mouse->action() == MouseAction::Press && mouse->button == 2 &&
          m_tasks.hit_test(mouse->x, mouse->y)) {
        const int row = m_tasks.scroll_offset() + mouse->y - m_tasks.rect().y;
        if (row < static_cast<int>(m_names.size()))
          show_menu(row, mouse->x, mouse->y);
        return;
      }
      route_mouse(*mouse, {&m_tasks});
      return;
    }

    if (const auto* key = std::get_if<KeyEvent>(&event);
        key && key->action == KeyAction::Press) {
      if (key->key == Key::F2 && !key->ctrl && !key->alt && !key->shift) {
        const auto list = m_tasks.rect();
        const int row = m_tasks.selected();
        if (row >= 0 && !list.empty()) {
          const int offset =
              std::clamp(row - m_tasks.scroll_offset(), 0, list.h - 1);
          show_menu(row, list.x + 1, list.y + offset);
        }
        return;
      }
      if (key->ch == U'q' && !key->ctrl && !key->alt) {
        quit();
        return;
      }
    }
    if (!m_tasks.on_event(event)) App::on_event(event);
  }

  auto on_render(Screen& screen) -> void override {
    screen.clear();
    screen.write_text(0, 0, "Tasks", theme::kFg, theme::kBg);
    screen.write_text(
        0, 1, "Up/Down selects. F2 or right-click opens actions. q quits.",
        theme::kDim, theme::kBg);
    m_tasks.set_geometry({0, 2, screen.cols(), std::max(0, screen.rows() - 2)});
    m_tasks.draw(screen);
    m_menu.draw(screen);
  }

 private:
  auto refresh(int selected) -> void {
    std::vector<std::string> labels;
    for (std::size_t i = 0; i < m_names.size(); ++i)
      labels.push_back((m_done[i] ? "[x] " : "[ ] ") + std::string{m_names[i]});
    m_tasks.set_items(std::move(labels));
    m_tasks.set_selected(selected);
  }

  auto show_menu(int row, int x, int y) -> void {
    m_tasks.set_selected(row);
    const auto index = static_cast<std::size_t>(row);
    m_menu.set_items({
        {"Mark complete",
         [this, index, row] {
           m_done[index] = true;
           refresh(row);
         },
         !m_done[index]},
        {"Reopen task",
         [this, index, row] {
           m_done[index] = false;
           refresh(row);
         },
         m_done[index]},
    });
    m_menu.open_at(x, y);
  }

  static constexpr std::array<std::string_view, 3> m_names{
      "Review patch", "Run native checks", "Write review notes"};
  std::array<bool, m_names.size()> m_done{false, true, false};
  ListWidget m_tasks;
  ContextMenu m_menu;
};

auto main() -> int {
  TaskList app;
  return app.run();
}
