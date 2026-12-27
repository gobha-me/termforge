#pragma once

#include <cstddef>
#include <deque>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include "termforge/widgets/scrollbar.hpp"
#include "termforge/widgets/widget.hpp"

namespace termforge {

struct ScrollViewItem {
  Widget* widget{nullptr};
  Rect bounds; // full slot in content cells
};

// A vertical cell viewport over application-owned widgets. Register each root
// once in a unique, acyclic tree and keep it alive through detach and any
// in-flight events and writes. Change registrations outside widget dispatch.
// The view updates borrowed geometry and focus while registered. Destruction
// makes no child calls; detach explicitly to clear a surviving child's state.
// Each visible child paints into its own clip-sized Screen. Its full geometry
// is expressed in that Screen's coordinates and may start at a negative
// origin. Scratch lifetime ends when the enclosing ScrollView::draw returns.
class ScrollView final : public Widget {
 public:
  ScrollView() = default;
  ScrollView(const ScrollView&) = delete;
  auto operator=(const ScrollView&) -> ScrollView& = delete;
  ScrollView(ScrollView&&) = delete;
  auto operator=(ScrollView&&) -> ScrollView& = delete;

  // Validate all descriptors before replacing the registration.
  [[nodiscard]] auto set_items(std::span<const ScrollViewItem> items)
      -> std::expected<void, ErrorEvent>;
  [[nodiscard]] auto set_offset(int offset) -> std::expected<void, ErrorEvent>;
  [[nodiscard]] auto offset() const noexcept -> int { return m_offset; }

  // The screen-visible content area from the current draw, excluding the bar.
  [[nodiscard]] auto viewport_rect() const noexcept -> Rect;
  [[nodiscard]] auto hit_test(int x, int y) const -> bool override;
  [[nodiscard]] auto focusable() const -> bool override;
  auto set_focused(bool focus) -> void override;

  // Forward drag and release here before ordinary mouse routing while true.
  [[nodiscard]] auto capturing() const noexcept -> bool;
  auto draw(Screen& screen) -> void override;
  // Forward ResizeEvent before routing input for the new Screen size.
  auto on_event(const Event& event) -> bool override;
  auto on_tick(std::chrono::duration<double> dt) -> void override;
  auto reset_transient() -> void override;

 private:
  friend class App;
  friend class Dialog;
  friend class FocusRing;
  friend class Notebook;

  // Each view owns its notification state. The weak link lets a late
  // attachment schedule retirement through an already hidden ancestor.
  struct Retirement {
    auto schedule() noexcept -> void;

    std::weak_ptr<Retirement> parent;
    bool pending{false};
  };

  struct Slot {
    ScrollViewItem item;
    Rect clip;       // in the Screen passed to this view
    Rect child_rect; // full geometry in the clip-sized scratch Screen
    bool prior_placement_pending{false};
    bool captured_before_adoption{false};

    [[nodiscard]] auto needs_retirement() const noexcept -> bool;
  };

  enum class FocusLayout { Published, Prepared };

  [[nodiscard]] auto current_layout() const noexcept -> bool;
  auto prepare_layout(Rect physical) -> void;
  auto resolve_focus() -> void;
  auto paint(Screen& screen, std::deque<Screen>& scratch_screens) -> void;
  auto publish_layout() -> void;
  auto unpublish_for_adoption() -> void;

  [[nodiscard]] auto page_rows() const noexcept -> int;
  auto change_offset(int next) -> void;
  auto invalidate_layout() -> void;
  auto hide(Slot& slot) -> void;
  static auto retire_slot(Slot& slot) -> void;
  auto retire_layout() -> void;
  [[nodiscard]] auto capture_recipient() const noexcept -> Widget*;
  auto cancel_capture() -> void;
  auto on_theme_changed() -> void override;

  [[nodiscard]] auto accepts_viewport_wheel(const MouseEvent& mouse) const
      -> bool;
  [[nodiscard]] static auto is_vertical_wheel(const MouseEvent& mouse) noexcept
      -> bool;
  [[nodiscard]] auto child_at(int x, int y, bool vertical_wheel = false) const
      -> const Slot*;
  auto on_mouse(const MouseEvent& mouse) -> bool;
  auto forward_event(Widget& child, const Event& event) -> bool;
  [[nodiscard]] auto focus_member(std::size_t index) -> Widget*;
  [[nodiscard]] auto has_focus_target(FocusLayout layout) const -> bool;
  [[nodiscard]] static auto member_focusable(const Widget& member,
                                             FocusLayout layout) -> bool;
  [[nodiscard]] auto find_focus(bool reverse, Widget* after,
                                FocusLayout layout = FocusLayout::Published)
      -> Widget*;
  auto select_focus(Widget* widget, std::optional<bool> reverse = std::nullopt)
      -> void;
  [[nodiscard]] auto focus_layout_pending() const -> bool;
  auto repair_focus(FocusLayout layout = FocusLayout::Published) -> bool;
  auto advance_focus(bool reverse) -> bool;
  auto enter_focus(bool reverse) -> void;

  static auto copy_slot(Screen& screen, const Screen& scratch, Rect clip)
      -> bool;

  std::vector<Slot> m_slots;
  std::shared_ptr<Retirement> m_retirement;
  Scrollbar m_bar;
  Widget* m_focus{nullptr};
  Widget* m_capture{nullptr};
  int m_height{0};
  int m_offset{0};
  std::optional<Rect> m_screen;
  Rect m_drawn_rect;
  Rect m_viewport;
  Rect m_bar_clip;
  mutable bool m_layout_valid{false};
};

} // namespace termforge
