#include <string>

#include "termforge/core/app.hpp"
#include "termforge/widgets/tree_view.hpp"

using namespace termforge;

class TreeDemo final : public App {
 public:
  auto configure() -> std::expected<void, ErrorEvent> {
    auto loaded = m_tree.set_nodes({
        {1, kTreeRoot, "Workspace"},
        {2, 1, "Source"},
        {3, 2, "main.cpp"},
        {4, 2, "widgets.cpp"},
        {5, 1, "Documentation"},
        {6, 5, "Guide"},
        {7, 5, "Reference"},
        {8, kTreeRoot, "Archive"},
        {9, 8, "2025"},
        {10, 8, "2026"},
    });
    if (!loaded) return loaded;
    m_tree.set_expanded(1, true);
    m_tree.set_expanded(2, true);
    m_tree.set_focused(true);
    m_tree.on_select([this](TreeNodeId id) {
      if (const auto label = m_tree.label(id))
        m_status = "Opened " + std::string{*label};
    });
    set_mouse_mode(MouseMode::Click);
    return {};
  }

 protected:
  auto on_render(Screen& screen) -> void override {
    screen.clear();
    m_tree.set_geometry({0, 1, screen.cols(), screen.rows() - 2});
    screen.write_text(
        0, 0, "Arrows navigate   Space toggles   Enter opens   Esc quits",
        theme::kFg, theme::kBg);
    m_tree.draw(screen);
    if (screen.rows() > 1)
      screen.write_text(0, screen.rows() - 1, m_status, theme::kDim,
                        theme::kBg);
  }

  auto on_event(const Event& event) -> void override {
    if (!m_tree.on_event(event)) App::on_event(event);
  }

 private:
  TreeView m_tree;
  std::string m_status;
};

auto main() -> int {
  TreeDemo app;
  if (!app.configure()) return 1;
  return app.run();
}
