#pragma once

#include <string>
#include <string_view>

#include "termforge/widgets/glyphs.hpp"
#include "termforge/widgets/widget.hpp"

namespace termforge {

// A passive one-cell rule centered across its geometry. The horizontal
// default uses the middle row; a vertical rule uses the middle column.
// An even cross-axis extent selects the upper or left middle cell.
class Separator final : public Widget {
 public:
  Separator() = default;
  explicit Separator(std::string_view label);

  auto set_orientation(ScrollOrientation orientation) -> void;
  [[nodiscard]] auto orientation() const noexcept -> ScrollOrientation {
    return m_orientation;
  }

  // Stores the label with terminal controls stripped. The label reads left
  // to right in either orientation and is centered and fitted by display
  // columns. A horizontal label reserves a space and rule cell on each side;
  // a vertical label uses the middle row and needs a rule cell above and
  // below. If no visible glyph fits, the rule is continuous.
  auto set_label(std::string_view label) -> void;
  [[nodiscard]] auto label() const noexcept -> const std::string& {
    return m_label;
  }

  // Defaults to Single or the widget's theme glyph family. An explicit style
  // takes precedence. Ascii changes the rule glyphs; label text stays UTF-8.
  auto set_style(BorderStyle style) -> void;
  [[nodiscard]] auto style() const noexcept -> BorderStyle { return m_style; }
  auto set_colors(Rgb fg, Rgb bg) -> void;

  // Repaints its rectangle and clips to the screen, keeping the line and
  // label anchored to the original geometry. Empty geometry draws nothing.
  auto draw(Screen& screen) -> void override;
  [[nodiscard]] auto focusable() const -> bool override { return false; }

 private:
  auto on_theme_changed() -> void override;

  ScrollOrientation m_orientation{ScrollOrientation::Horizontal};
  std::string m_label;
  BorderStyle m_style{BorderStyle::Single};
  Rgb m_fg{theme::kDim}, m_bg{theme::kBg};
  bool m_style_override{false}, m_colors_override{false};
};

} // namespace termforge
