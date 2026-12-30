#pragma once

#include <chrono>
#include <string>
#include <string_view>

#include "termforge/widgets/frame.hpp"
#include "termforge/widgets/widget.hpp"

namespace termforge {

// Passive, application-owned help for one anchor. The app draws it after
// the underlying controls and forwards input before normal routing. The
// tooltip stores its text and anchor geometry by value.
class Tooltip final : public Widget {
 public:
  using Clock = std::chrono::steady_clock;
  static constexpr auto kHoverDelay = std::chrono::milliseconds{500};
  static constexpr auto kHoverDuration = std::chrono::seconds{4};
  static constexpr int kMaxWidth = 48;

  Tooltip() = default;
  explicit Tooltip(std::string_view text);

  // Copies and sanitizes a short, single-line description.
  auto set_text(std::string_view text) -> void;
  [[nodiscard]] auto text() const noexcept -> const std::string& {
    return m_text;
  }
  auto set_style(BorderStyle style) -> void;

  // Set from the control's current layout/focus. Movement cancels hover.
  // The keyboard popup follows a moving, visible anchor. For a replacement
  // control or a hidden UI, also reset_transient().
  auto set_anchor(Rect anchor) -> void;
  auto set_anchor_focused(bool focused) -> void;

  // Forward input explicitly, including moves outside the anchor. Hover
  // starts on entry and expires kHoverDelay + kHoverDuration after entry.
  // An unmodified F1 press opens help for a focused anchor. A plain Escape
  // press, click, release, drag, or wheel event dismisses either kind.
  // Focus loss dismisses keyboard help. Widget::on_event stays a no-op.
  auto observe(const Event& event, Clock::time_point now) -> void;
  // Advance with the same monotonic clock used for observe. Invoke before
  // drawing, even when there is no new input.
  auto update(Clock::time_point now) -> void;
  auto reset_transient() -> void override;

  // Places the popup beside the visible part of the anchor, within the
  // screen. rect() then reports the painted bounds (or an empty rect).
  // The underlying cells are repainted by their owners on the next frame.
  auto draw(Screen& screen) -> void override;
  [[nodiscard]] auto focusable() const -> bool override { return false; }
  auto set_focused(bool) -> void override {}
  [[nodiscard]] auto hit_test(int, int) const -> bool override { return false; }

 private:
  enum class State { Hidden, Waiting, Hover, Keyboard };

  auto set_state(State state) -> void;
  [[nodiscard]] auto showing() const noexcept -> bool;
  auto on_theme_changed() -> void override;

  std::string m_text;
  Frame m_border;
  Rect m_anchor;
  Rect m_viewport;
  Clock::time_point m_entered{};
  State m_state{State::Hidden};
  Rgb m_fg{theme::kFg}, m_bg{theme::kBg};
  bool m_anchor_focused{false};
  bool m_pointer_inside{false};
  bool m_layout_pending{false};
};

} // namespace termforge
