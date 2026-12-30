#include "termforge/widgets/separator.hpp"

#include <cstdint>

#include "detail/width.hpp"
#include "termforge/core/text.hpp"

namespace termforge {

Separator::Separator(std::string_view label) : m_label(text::sanitize(label)) {
}

auto Separator::set_orientation(ScrollOrientation orientation) -> void {
  m_orientation = orientation;
  mark_dirty();
}

auto Separator::set_label(std::string_view label) -> void {
  m_label = text::sanitize(label);
  mark_dirty();
}

auto Separator::set_style(BorderStyle style) -> void {
  m_style_override = true;
  m_style = style;
  mark_dirty();
}

auto Separator::set_colors(Rgb fg, Rgb bg) -> void {
  m_colors_override = true;
  m_fg = fg;
  m_bg = bg;
  mark_dirty();
}

auto Separator::on_theme_changed() -> void {
  if (!m_style_override) m_style = theme_glyphs(BorderStyle::Single);
  if (!m_colors_override) {
    m_fg = theme_color(&Theme::muted, theme::kDim);
    m_bg = theme_color(&Theme::content_bg, theme::kBg);
  }
}

auto Separator::draw(Screen& screen) -> void {
  clear_dirty();
  const Rect r = rect();
  const Rect visible = r.intersect({0, 0, screen.cols(), screen.rows()});
  if (visible.empty()) return;

  screen.fill_rect(visible.x, visible.y, visible.w, visible.h, m_fg, m_bg);

  // Center against the assigned rectangle before clipping. Its center may
  // fall beyond the signed-int range even when an edge is on screen.
  const auto center_x = std::int64_t{r.x} + (r.w - 1) / 2;
  const auto center_y = std::int64_t{r.y} + (r.h - 1) / 2;
  const int right = visible.x + visible.w;
  const int bottom = visible.y + visible.h;
  const bool horizontal = m_orientation == ScrollOrientation::Horizontal;
  const auto glyphs = grid_glyphs(m_style);
  if (horizontal && center_y >= visible.y && center_y < bottom) {
    for (int x = visible.x; x < right; ++x)
      screen.write_text(x, static_cast<int>(center_y), glyphs.horizontal, m_fg,
                        m_bg);
  } else if (!horizontal && center_x >= visible.x && center_x < right) {
    for (int y = visible.y; y < bottom; ++y)
      screen.write_text(static_cast<int>(center_x), y, glyphs.vertical, m_fg,
                        m_bg);
  }

  if (m_label.empty() || center_y < visible.y || center_y >= bottom) return;
  if (!horizontal && r.h < 3) return;
  constexpr int kPadding = 1;
  constexpr int kRuleEnd = 1;
  const int budget = horizontal ? r.w - 2 * (kPadding + kRuleEnd) : r.w;
  const auto fitted = detail::truncate_to_width(m_label, budget);
  const int width = detail::display_width(fitted);
  if (width == 0) return;

  const auto label_x = std::int64_t{r.x} + (r.w - width) / 2;
  const int padding = horizontal ? kPadding : 0;
  if (label_x - padding >= right) return;
  const int y = static_cast<int>(center_y);
  if (horizontal) {
    screen.fill_rect(static_cast<int>(label_x - padding), y,
                     width + 2 * padding, 1, m_fg, m_bg);
  }
  screen.write_text(static_cast<int>(label_x), y, fitted, m_fg, m_bg);
}

} // namespace termforge
