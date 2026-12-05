#include "termforge/widgets/tooltip.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "detail/width.hpp"
#include "termforge/core/text.hpp"

namespace termforge {

Tooltip::Tooltip(std::string text) { set_text(std::move(text)); }

auto Tooltip::set_text(std::string text) -> void {
  auto clean = termforge::text::sanitize(text);
  if (m_text == clean) return;
  m_text = std::move(clean);
  mark_dirty();
}

auto Tooltip::hover_ready() const noexcept -> bool {
  return m_hovered && m_hover_anchor == rect() &&
         m_hover_elapsed >= m_hover_delay;
}

auto Tooltip::set_hover_delay(std::chrono::milliseconds delay) -> void {
  const bool was_ready = hover_ready();
  m_hover_delay = std::clamp(delay, std::chrono::milliseconds{0},
                            std::chrono::milliseconds{5000});
  if (was_ready != hover_ready()) mark_dirty();
}

auto Tooltip::on_event(const Event& ev) -> bool {
  if (const auto* mouse = std::get_if<MouseEvent>(&ev)) {
    if (mouse->action() == MouseAction::Move &&
        rect().contains(mouse->x, mouse->y)) {
      if (!m_hovered || m_hover_anchor != rect()) {
        reset_transient();
        m_hovered = true;
        m_hover_anchor = rect();
        if (hover_ready()) mark_dirty();
      }
      m_hover_x = mouse->x;
      m_hover_y = mouse->y;
    } else {
      reset_transient();
    }
  } else if (std::holds_alternative<ResizeEvent>(ev)) {
    reset_transient();
  }
  return false;
}

auto Tooltip::on_tick(std::chrono::duration<double> dt) -> void {
  if (!m_hovered) return;
  if (m_hover_anchor != rect()) {
    reset_transient();
    return;
  }
  if (!(dt.count() > 0) || !std::isfinite(dt.count())) return;

  const bool was_ready = hover_ready();
  // Saturate at the maximum configurable delay, not the current delay:
  // changing the delay can re-evaluate the same dwell.
  constexpr std::chrono::duration<double> limit{5};
  m_hover_elapsed += std::min(dt, limit - m_hover_elapsed);
  if (was_ready != hover_ready()) mark_dirty();
}

auto Tooltip::reset_transient() -> void {
  if (!m_hovered) return;
  if (m_hover_elapsed >= m_hover_delay) mark_dirty();
  m_hovered = false;
  m_hover_elapsed = {};
}

auto Tooltip::draw(Screen& screen) -> void {
  if (m_hovered && m_hover_anchor != rect()) reset_transient();
  clear_dirty();
  const Rect viewport{0, 0, screen.cols(), screen.rows()};
  const Rect anchor = rect().intersect(viewport);
  if (anchor.empty() || m_text.empty()) return;
  if (!focused() &&
      !(hover_ready() && anchor.contains(m_hover_x, m_hover_y))) return;

  // Prefer the row below the visible anchor, then above. Never paint over
  // the anchor itself, even on a one-row screen.
  int y = anchor.y + anchor.h;
  if (y >= viewport.h) y = anchor.y - 1;
  if (y < 0) return;

  // Cap the popup to a short help line and to the available grid width.
  // ASCII brackets identify it even without color; on tiny grids give all
  // columns to the text instead. Truncation never splits a wide code point.
  const int budget = std::min(viewport.w, 80);
  const bool framed = budget >= 4;
  const auto content =
      detail::truncate_to_width(m_text, budget - (framed ? 2 : 0));
  const int content_width = detail::display_width(content);
  if (content_width == 0) return;
  const int width = content_width + (framed ? 2 : 0);
  const int x = std::min(anchor.x, viewport.w - width);
  const Rgb fg = theme_color(&Theme::surface_fg, theme::kDropdownFg);
  const Rgb bg = theme_color(&Theme::surface_bg, theme::kDropdownBg);
  screen.fill_rect(x, y, width, 1, fg, bg);
  if (framed) screen.write_text(x, y, "[", fg, bg);
  screen.write_text(x + (framed ? 1 : 0), y, content, fg, bg);
  if (framed) screen.write_text(x + width - 1, y, "]", fg, bg);
}

} // namespace termforge
