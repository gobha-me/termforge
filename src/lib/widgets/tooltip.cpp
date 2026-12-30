#include "termforge/widgets/tooltip.hpp"

#include <algorithm>

#include "detail/width.hpp"
#include "termforge/core/text.hpp"

namespace termforge {

Tooltip::Tooltip(std::string_view text) : m_text(text::sanitize(text)) {
}

auto Tooltip::set_text(std::string_view text) -> void {
  m_text = text::sanitize(text);
  if (m_text.empty()) set_state(State::Hidden);
  mark_dirty();
}

auto Tooltip::set_style(BorderStyle style) -> void {
  m_border.set_style(style);
  mark_dirty();
}

auto Tooltip::on_theme_changed() -> void {
  m_fg = theme_color(&Theme::surface_fg, theme::kFg);
  m_bg = theme_color(&Theme::surface_bg, theme::kBg);
  if (const auto& theme = theme_snapshot()) {
    auto chrome = *theme;
    chrome.content_bg = m_bg;
    m_border.set_theme(chrome);
  } else {
    m_border.clear_theme();
  }
}

auto Tooltip::set_anchor(Rect anchor) -> void {
  if (m_anchor == anchor) return;
  m_anchor = anchor;
  m_pointer_inside = false;
  if (m_state != State::Keyboard) set_state(State::Hidden);
  mark_dirty();
}

auto Tooltip::set_anchor_focused(bool focused) -> void {
  m_anchor_focused = focused;
  if (!focused && m_state == State::Keyboard) set_state(State::Hidden);
}

auto Tooltip::showing() const noexcept -> bool {
  return m_state == State::Hover || m_state == State::Keyboard;
}

auto Tooltip::set_state(State state) -> void {
  const bool was_showing = showing();
  m_state = state;
  if (showing() != was_showing) mark_dirty();
}

auto Tooltip::reset_transient() -> void {
  m_pointer_inside = false;
  set_state(State::Hidden);
}

auto Tooltip::observe(const Event& event, Clock::time_point now) -> void {
  if (const auto* mouse = std::get_if<MouseEvent>(&event)) {
    const bool inside =
        m_anchor.intersect(m_viewport).contains(mouse->x, mouse->y);
    const bool entered = inside && !m_pointer_inside;
    m_pointer_inside = inside;
    if (mouse->action() != MouseAction::Move) {
      set_state(State::Hidden);
    } else if (m_state != State::Keyboard) {
      if (!inside) {
        set_state(State::Hidden);
      } else if (entered && !m_text.empty()) {
        m_entered = now;
        set_state(State::Waiting);
      }
    }
  } else if (const auto* key = std::get_if<KeyEvent>(&event)) {
    if (key->action != KeyAction::Press || key->ctrl || key->alt || key->shift)
      return;
    if (key->key == Key::Escape) set_state(State::Hidden);
    // App dispatches resize before input. Let draw() check visibility against
    // the new layout when F1 arrives before the anchor has been laid out.
    if (key->key == Key::F1 && m_anchor_focused && !m_text.empty() &&
        (m_layout_pending || !m_anchor.intersect(m_viewport).empty()))
      set_state(State::Keyboard);
  } else if (std::holds_alternative<ResizeEvent>(event)) {
    m_viewport = {};
    m_pointer_inside = false;
    m_layout_pending = true;
    if (m_state != State::Keyboard) set_state(State::Hidden);
  }
}

auto Tooltip::update(Clock::time_point now) -> void {
  if (m_state != State::Waiting && m_state != State::Hover) return;

  // Compare against entry-based deadlines so a delayed update can skip an
  // obsolete popup. The guard keeps even synthetic clock extremes defined.
  const auto reached = [&](Clock::duration delay) {
    return m_entered <= Clock::time_point::max() - delay &&
           now >= m_entered + delay;
  };
  if (reached(kHoverDelay + kHoverDuration))
    set_state(State::Hidden);
  else if (m_state == State::Waiting && reached(kHoverDelay))
    set_state(State::Hover);
}

auto Tooltip::draw(Screen& screen) -> void {
  m_layout_pending = false;
  m_viewport = {0, 0, screen.cols(), screen.rows()};
  const Rect anchor = m_anchor.intersect(m_viewport);
  set_geometry({});
  if (anchor.empty()) reset_transient();
  clear_dirty();
  if (!showing()) return;

  const int below = m_viewport.h - (anchor.y + anchor.h);
  const int above = anchor.y;
  const int width = std::min(kMaxWidth, m_viewport.w);
  const auto framed_text = detail::truncate_to_width(m_text, width - 2);
  const bool framed =
      std::max(above, below) >= 3 && detail::display_width(framed_text) > 0;
  const auto body =
      framed ? framed_text : detail::truncate_to_width(m_text, width);
  const int columns = detail::display_width(body);
  const int rows = framed ? 3 : 1;
  if (columns == 0 || std::max(above, below) < rows) return;

  const int inset = framed ? 1 : 0;
  const int popup_width = columns + 2 * inset;
  const Rect popup{std::min(anchor.x, m_viewport.w - popup_width),
                   below >= rows ? anchor.y + anchor.h : anchor.y - rows,
                   popup_width, rows};
  set_geometry(popup);
  if (framed) {
    m_border.set_geometry(popup);
    m_border.draw(screen);
  }
  screen.write_text(popup.x + inset, popup.y + inset, body, m_fg, m_bg);
}

} // namespace termforge
