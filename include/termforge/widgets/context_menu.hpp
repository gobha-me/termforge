#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "termforge/widgets/detail/dropdown.hpp"
#include "termforge/widgets/glyphs.hpp"
#include "termforge/widgets/widget.hpp"

namespace termforge {

// An application-owned popup of actions. Call open_at from a keyboard command
// or a pointer press on the target. Draw after the underlying widgets and
// offer events here before ordinary key and pointer routing (including
// presses outside the popup for click-away dismissal).
class ContextMenu final : public Widget {
 public:
  struct Item {
    std::string label;
    std::function<void()> action;
    // Disabled rows can be highlighted. Activation leaves the popup open.
    bool enabled{true};
  };

  auto set_items(std::vector<Item> items) -> void;

  // Start a fresh showing at the requested top-left cell. The next draw
  // clamps the popup to the screen. An empty list stays closed.
  auto open_at(int x, int y) -> void;
  auto close() -> void;
  [[nodiscard]] auto is_open() const noexcept -> bool {
    return m_selected >= 0;
  }

  // Selects the marker family. Ascii keeps the menu chrome seven-bit.
  auto set_style(BorderStyle style) -> void;

  auto draw(Screen& screen) -> void override;
  auto on_event(const Event& ev) -> bool override;
  [[nodiscard]] auto hit_test(int x, int y) const -> bool override;
  auto reset_transient() -> void override { close(); }

 private:
  auto clear_paint() -> void;
  auto handle_mouse(const MouseEvent& mouse) -> bool;

  std::vector<Item> m_items;
  int m_anchor_x{0};
  int m_anchor_y{0};
  int m_selected{-1};
  int m_scroll{0};
  int m_width{0};
  detail::DropdownPaintSnapshot m_paint;
  std::optional<BorderStyle> m_style;
};

} // namespace termforge
