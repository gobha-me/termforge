// TermForge example: a deterministic, application-owned hierarchy copied
// into TreeView. The widget never traverses the filesystem.
#include <format>
#include <string>

#include "termforge/core/app.hpp"
#include "termforge/widgets/tree_view.hpp"

using namespace termforge;

class TreeDemo final : public App {
 public:
  TreeDemo() {
    const auto configured = m_tree.set_nodes({
        {1, kTreeRoot, "Project"},
        {2, 1, "src"},
        {3, 2, "main.cpp"},
        {4, 2, "widgets.cpp"},
        {5, 1, "docs"},
        {6, 5, "Guide"},
        {7, 5, "日本語"},
        {8, kTreeRoot, "Archive"},
        {9, 8, "2025"},
        {10, 8, "2026"},
    });
    if (!configured) m_status = configured.error().message;
    m_tree.set_expanded(1, true);
    m_tree.set_focused(true);
    m_tree.on_select([this](TreeNodeId id) {
      m_status = std::format("Activated id {}", id);
      request_render();
    });
    set_mouse_mode(MouseMode::Click);
  }

 protected:
  auto on_render(Screen& screen) -> void override {
    screen.clear();
    if (screen.rows() < 3 || screen.cols() < 2) {
      m_tree.set_geometry({});
      screen.write_text(0, 0, "Resize", theme::kFg, theme::kBg);
      return;
    }
    screen.write_text(0, 0,
                      "Tree: arrows / Space / Enter | F1 ASCII | Esc quit",
                      theme::kFg, theme::kBg);
    m_tree.set_geometry({0, 1, screen.cols(), screen.rows() - 2});
    m_tree.draw(screen);
    screen.write_text(0, screen.rows() - 1, m_status, theme::kDim, theme::kBg);
  }

  auto on_event(const Event& event) -> void override {
    if (const auto* key = std::get_if<KeyEvent>(&event);
        key && key->key == Key::F1 && key->action != KeyAction::Release) {
      m_tree.set_style(m_tree.style() == BorderStyle::Ascii
                           ? BorderStyle::Single
                           : BorderStyle::Ascii);
      request_render();
      return;
    }
    if (m_tree.on_event(event)) {
      request_render();
      return;
    }
    App::on_event(event);
  }

 private:
  TreeView m_tree;
  std::string m_status{"Expand a branch or activate a row."};
};

auto main() -> int {
  TreeDemo app;
  return app.run();
}
