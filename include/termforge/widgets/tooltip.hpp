#pragma once

// TermForge — Tooltip: passive, single-line help for an app-owned anchor.

#include <chrono>
#include <string>

#include "termforge/widgets/widget.hpp"

namespace termforge {

class Tooltip final : public Widget {
 public:
  Tooltip() = default;
  explicit Tooltip(std::string text);

  // Owned, sanitized single-line text. Empty text paints nothing.
  auto set_text(std::string text) -> void;
  [[nodiscard]] auto text() const noexcept -> const std::string& {
    return m_text;
  }

  // Default 500ms; clamp to [0, 5s]. Changing the delay applies to the
  // current hover without requiring a new pointer movement.
  auto set_hover_delay(std::chrono::milliseconds delay) -> void;
  [[nodiscard]] auto hover_delay() const noexcept -> std::chrono::milliseconds {
    return m_hover_delay;
  }

  // Demand-mode apps must keep ticking while a dwell is pending, even
  // though its visible appearance has not yet changed.
  [[nodiscard]] auto hover_pending() const noexcept -> bool {
    return m_hovered && m_hover_anchor == rect() &&
           m_hover_elapsed < m_hover_delay;
  }

  // rect() is the anchor, not the popup. The app mirrors the anchor's focus
  // via set_focused() for immediate keyboard help. Tooltip never takes focus
  // or participates in hit-tested input routing.
  [[nodiscard]] auto focusable() const -> bool override { return false; }
  [[nodiscard]] auto hit_test(int, int) const -> bool override { return false; }

  // Forward events as an observer BEFORE ordinary routing, including motion
  // outside the anchor. Always returns false. Forward ticks even when hidden.
  auto on_event(const Event& ev) -> bool override;
  auto on_tick(std::chrono::duration<double> dt) -> void override;
  auto reset_transient() -> void override;

  // Draw after the underlying cell content; the app must repaint that
  // content on subsequent frames to erase a moved/hidden tooltip.
  auto draw(Screen& screen) -> void override;

 private:
  [[nodiscard]] auto hover_ready() const noexcept -> bool;
  std::string m_text;
  std::chrono::milliseconds m_hover_delay{500};
  std::chrono::duration<double> m_hover_elapsed{};
  Rect m_hover_anchor{};
  int m_hover_x{0}, m_hover_y{0};
  bool m_hovered{false};
};

} // namespace termforge
