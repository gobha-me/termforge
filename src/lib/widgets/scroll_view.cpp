#include "termforge/widgets/scroll_view.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <utility>
#include <variant>

#include "detail/utf8.hpp"
#include "detail/width.hpp"
#include "termforge/widgets/detail/viewport.hpp"

namespace termforge {
namespace {

using Wide = std::int64_t;

auto project_slot(Rect content, Rect view, int offset, Rect viewport)
    -> std::pair<Rect, Rect> {
  const Wide x = Wide{view.x} + content.x;
  const Wide y = Wide{view.y} + content.y - offset;
  const Wide left = std::max(x, Wide{viewport.x});
  const Wide top = std::max(y, Wide{viewport.y});
  const Wide right = std::min(x + content.w, Wide{viewport.x} + viewport.w);
  const Wide bottom = std::min(y + content.h, Wide{viewport.y} + viewport.h);
  if (viewport.empty() || right <= left || bottom <= top) return {};

  // The clip is inside the Screen. Each local origin is between zero and
  // minus the hidden prefix of that slot, which fits in its own int extent.
  return {{static_cast<int>(left), static_cast<int>(top),
           static_cast<int>(right - left), static_cast<int>(bottom - top)},
          {static_cast<int>(x - left), static_cast<int>(y - top), content.w,
           content.h}};
}

auto translated(MouseEvent mouse, Rect clip) -> MouseEvent {
  mouse.x -= clip.x;
  mouse.y -= clip.y;
  return mouse;
}

auto wide_lead(std::string_view text) -> bool {
  char32_t base = 0;
  std::size_t length = 0;
  return detail::utf8_decode(text, base, length) &&
         detail::char_width(base) == 2;
}

} // namespace

auto ScrollView::Retirement::schedule() noexcept -> void {
  if (std::exchange(pending, true)) return;
  if (const auto ancestor = parent.lock()) ancestor->schedule();
}

auto ScrollView::Slot::needs_retirement() const noexcept -> bool {
  if (!clip.empty() || prior_placement_pending) return true;
  const auto* nested = dynamic_cast<const ScrollView*>(item.widget);
  return nested && nested->m_retirement && nested->m_retirement->pending;
}

auto ScrollView::set_items(std::span<const ScrollViewItem> items)
    -> std::expected<void, ErrorEvent> {
  std::vector<Slot> next;
  next.reserve(items.size());
  int height = 0;
  for (const auto& item : items) {
    const Rect r = item.bounds;
    const Wide bottom = Wide{r.y} + r.h;
    if (!item.widget || item.widget == this || r.empty() || r.x < 0 ||
        r.y < 0 || Wide{r.x} + r.w > std::numeric_limits<int>::max() ||
        bottom > std::numeric_limits<int>::max())
      return std::unexpected(ErrorEvent{Severity::Warning, "ScrollView",
                                        "Invalid child or content bounds"});
    if (std::ranges::any_of(next, [&](const Slot& slot) {
          return slot.item.widget == item.widget ||
                 !slot.item.bounds.intersect(r).empty();
        }))
      return std::unexpected(
          ErrorEvent{Severity::Warning, "ScrollView",
                     "Duplicate child or overlapping slots"});
    next.push_back(Slot{item, {}, {}});
    height = std::max(height, static_cast<int>(bottom));
  }

  if (std::ranges::equal(m_slots, next, [](const Slot& a, const Slot& b) {
        return a.item.widget == b.item.widget && a.item.bounds == b.item.bounds;
      }))
    return {};

  // Allocate notification state before changing any borrowed layout.
  if (!m_retirement) m_retirement = std::make_shared<Retirement>();
  for (const auto& slot : next) {
    if (auto* nested = dynamic_cast<ScrollView*>(slot.item.widget);
        nested && !nested->m_retirement)
      nested->m_retirement = std::make_shared<Retirement>();
  }

  for (auto& slot : next) {
    auto* root = slot.item.widget;
    const auto old =
        std::ranges::find_if(m_slots, [root](const Slot& previous) {
          return previous.item.widget == root;
        });
    if (old != m_slots.end()) {
      slot.clip = old->clip;
      slot.child_rect = old->child_rect;
      slot.prior_placement_pending = old->prior_placement_pending;
      slot.captured_before_adoption = old->captured_before_adoption;
    } else {
      // Use geometry as a conservative placement signal at registration.
      // Bounds can be assigned before draw, and cleared bounds carry no
      // history.
      slot.prior_placement_pending = !root->rect().empty();
      if (auto* nested = dynamic_cast<ScrollView*>(root)) {
        nested->unpublish_for_adoption();
        nested->m_retirement->parent = m_retirement;
      }
      if (slot.needs_retirement()) m_retirement->schedule();
      root->set_geometry({});
      if (root->focused()) root->set_focused(false);
    }
  }
  for (auto& slot : m_slots) {
    auto* root = slot.item.widget;
    if (std::ranges::none_of(next, [root](const Slot& replacement) {
          return replacement.item.widget == root;
        })) {
      hide(slot);
      if (auto* nested = dynamic_cast<ScrollView*>(root))
        nested->m_retirement->parent.reset();
    }
  }
  m_slots = std::move(next);
  m_height = height;
  m_offset = std::clamp(m_offset, 0, std::max(0, m_height - page_rows()));
  invalidate_layout();
  return {};
}

auto ScrollView::set_offset(int offset) -> std::expected<void, ErrorEvent> {
  if (offset < 0)
    return std::unexpected(
        ErrorEvent{Severity::Warning, "ScrollView", "Negative scroll offset"});
  // Clamping observes the current rectangle even if the offset stays put.
  (void)current_layout();
  change_offset(std::min(offset, std::max(0, m_height - page_rows())));
  return {};
}

auto ScrollView::page_rows() const noexcept -> int {
  const Rect bounds = rect();
  if (bounds.empty() || (m_screen && bounds.intersect(*m_screen).empty()))
    return 0;
  return bounds.h;
}

auto ScrollView::change_offset(int next) -> void {
  if (next == m_offset) return;
  m_offset = next;
  invalidate_layout();
}

auto ScrollView::invalidate_layout() -> void {
  m_layout_valid = false;
  cancel_capture();
  mark_dirty();
}

auto ScrollView::current_layout() const noexcept -> bool {
  // Inherited set_geometry has no notification. An observed mismatch
  // retires this snapshot even if the rectangle is restored before draw.
  if (rect() != m_drawn_rect) m_layout_valid = false;
  return m_layout_valid;
}

auto ScrollView::viewport_rect() const noexcept -> Rect {
  return current_layout() ? m_viewport : Rect{};
}

auto ScrollView::capturing() const noexcept -> bool {
  return current_layout() && capture_recipient();
}

auto ScrollView::capture_recipient() const noexcept -> Widget* {
  if (const auto* nested = dynamic_cast<const ScrollView*>(m_capture);
      nested && !nested->capturing())
    return nullptr;
  return m_capture;
}

auto ScrollView::cancel_capture() -> void {
  if (auto* root = std::exchange(m_capture, nullptr)) {
    // A nested view may already have ended this gesture independently.
    if (auto* nested = dynamic_cast<ScrollView*>(root))
      nested->cancel_capture();
    else
      root->reset_transient();
    mark_dirty();
  }
}

auto ScrollView::hide(Slot& slot) -> void {
  auto* root = slot.item.widget;
  if (m_capture == root) m_capture = nullptr;
  if (m_focus == root) {
    m_focus = nullptr;
    mark_dirty();
  }
  retire_slot(slot);
}

auto ScrollView::retire_slot(Slot& slot) -> void {
  slot.clip = {};
  slot.child_rect = {};
  slot.prior_placement_pending = false;
  slot.captured_before_adoption = false;
  auto* root = slot.item.widget;
  if (auto* nested = dynamic_cast<ScrollView*>(root)) {
    nested->retire_layout();
    return;
  }
  if (root->focused()) root->set_focused(false);
  root->set_geometry({});
  root->reset_transient();
}

auto ScrollView::retire_layout() -> void {
  // A parent can clear and later restore our bounds between layout queries.
  m_layout_valid = false;
  set_geometry({});
  m_viewport = {};
  m_bar_clip = {};
  // Retirement resets each visible child once, including a capture recipient.
  m_capture = nullptr;
  Widget::set_focused(false);
  if (m_bar.focused()) m_bar.set_focused(false);
  if (m_retirement && m_retirement->pending) {
    for (auto& slot : m_slots)
      if (slot.needs_retirement()) retire_slot(slot);
    m_retirement->pending = false;
  }
  mark_dirty();
}

auto Screen::record_scroll_view_paint(Rect clip) -> void {
  auto& paint = m_scroll_view_paint.frame;
  if (!paint || paint->next_region == 0) return;

  clip = clip.intersect({0, 0, cols(), rows()});
  // A physical paint supersedes older fallbacks at these coordinates. Keep
  // only the latest cutoff per cell, even if the same clip paints repeatedly.
  for (int y = clip.y; y < clip.y + clip.h; ++y)
    for (int x = clip.x; x < clip.x + clip.w; ++x)
      paint->first_region_by_cell.insert_or_assign({x, y}, paint->next_region);
}

auto ScrollView::copy_slot(Screen& screen, const Screen& scratch, Rect clip)
    -> bool {
  // A child can resize, replace or move from its Screen. Only a complete
  // grid of the original dimensions can be composited.
  const auto cell_count =
      static_cast<std::size_t>(clip.w) * static_cast<std::size_t>(clip.h);
  if (scratch.cols() != clip.w || scratch.rows() != clip.h ||
      scratch.m_cells.size() != cell_count)
    return false;

  constexpr std::string_view continuation{"\0", 1};
  for (int y = 0; y < clip.h; ++y) {
    bool paired = false;
    for (int x = 0; x < clip.w; ++x) {
      auto text = scratch.text_at(x, y);
      if (text == continuation && !paired) text = " ";
      const bool wide = wide_lead(text);
      paired =
          wide && x + 1 < clip.w && scratch.text_at(x + 1, y) == continuation;
      if (wide && !paired) text = " ";
      screen.restore_cell(clip.x + x, clip.y + y, scratch.at(x, y), text);
    }
  }
  screen.record_scroll_view_paint(clip);
  return true;
}

auto ScrollView::draw(Screen& screen) -> void {
  prepare_layout({0, 0, screen.cols(), screen.rows()});
  resolve_focus();

  // Keep each clip-sized scratch distinct for the full composition, even
  // if another child has kept a mutable Cell reference.
  std::deque<Screen> scratch_screens;
  paint(screen, scratch_screens);

  // A malformed scratch or a change in eligibility during paint can retire
  // the selected target. Repair routing without painting any child again.
  resolve_focus();
  publish_layout();
}

auto ScrollView::prepare_layout(Rect physical) -> void {
  const Rect bounds = rect();
  const bool cancel_previous_capture =
      m_screen != physical || !current_layout();
  if (cancel_previous_capture) mark_dirty();
  m_layout_valid = false;
  m_screen = physical;
  m_drawn_rect = bounds;

  const Rect visible = bounds.intersect(physical);
  if (!visible.empty() && m_retirement) m_retirement->schedule();
  m_viewport = visible;
  m_bar_clip = {};
  if (!m_viewport.empty()) {
    m_offset = detail::clamp_offset(m_offset, m_height, bounds.h);
    const int visible_right = m_viewport.x + m_viewport.w;
    if (m_viewport.w >= 2 && m_height > bounds.h &&
        Wide{bounds.x} + bounds.w == visible_right) {
      m_bar.set_geometry({visible_right - 1, bounds.y, 1, bounds.h});
      m_bar_clip = m_bar.rect().intersect(physical);
      --m_viewport.w;
      // The offset above is already in the range accepted by Scrollbar.
      m_bar.set_viewport({m_height, m_offset, bounds.h}).value();
    }
  }
  if (m_bar_clip.empty() && m_focus == &m_bar) select_focus(nullptr);

  for (auto& slot : m_slots) {
    const auto [clip, local] =
        project_slot(slot.item.bounds, bounds, m_offset, m_viewport);
    if (clip.empty()) {
      if (slot.needs_retirement()) {
        hide(slot);
      } else if (m_focus == slot.item.widget) {
        // A retired view remembers its selection if it is visible again.
        m_focus = nullptr;
      }
      continue;
    }
    auto* root = slot.item.widget;
    auto* nested = dynamic_cast<ScrollView*>(root);
    const bool cancel =
        m_capture == root && (cancel_previous_capture || clip != slot.clip ||
                              local != slot.child_rect);
    if (cancel && !nested)
      cancel_capture();
    else if (slot.captured_before_adoption)
      root->reset_transient();
    slot.prior_placement_pending = false;
    slot.captured_before_adoption = false;
    slot.clip = clip;
    slot.child_rect = local;
    root->set_geometry(local);
    if (nested) {
      // Let the nested clip retire a hidden recipient before cancelling.
      nested->prepare_layout({0, 0, clip.w, clip.h});
      if (cancel) cancel_capture();
    }
  }
}

auto ScrollView::resolve_focus() -> void {
  if (!repair_focus(FocusLayout::Prepared)) return;
  if (auto* nested = dynamic_cast<ScrollView*>(m_focus)) {
    nested->resolve_focus();
    if (nested->dirty()) mark_dirty();
  }
}

auto ScrollView::paint(Screen& screen, std::deque<Screen>& scratch_screens)
    -> void {
  const Rect visible = m_drawn_rect.intersect(*m_screen);
  const Rgb fg = theme_color(&Theme::content_fg, theme::kFg);
  const Rgb bg = theme_color(&Theme::content_bg, theme::kBg);
  screen.fill_rect(visible.x, visible.y, visible.w, visible.h, fg, bg);
  screen.record_scroll_view_paint(visible);
  for (auto& slot : m_slots) {
    if (slot.clip.empty()) continue;
    Screen& scratch = scratch_screens.emplace_back(slot.clip.w, slot.clip.h);
    scratch.clear(fg, bg);
    if (auto* nested = dynamic_cast<ScrollView*>(slot.item.widget))
      nested->paint(scratch, scratch_screens);
    else
      slot.item.widget->draw(scratch);
    if (!copy_slot(screen, scratch, slot.clip)) hide(slot);
  }
  if (!m_bar_clip.empty()) {
    m_bar.draw(screen);
    screen.record_scroll_view_paint(m_bar_clip);
  }
  clear_dirty();
}

auto ScrollView::publish_layout() -> void {
  for (const auto& slot : m_slots) {
    if (slot.clip.empty()) continue;
    if (auto* nested = dynamic_cast<ScrollView*>(slot.item.widget))
      nested->publish_layout();
  }
  m_capture = capture_recipient();
  m_layout_valid = true;
}

auto ScrollView::unpublish_for_adoption() -> void {
  m_layout_valid = false;
  // End routing immediately. First placement will reset the old recipient
  // once, through either visible placement or retirement.
  auto* captured = std::exchange(m_capture, nullptr);
  for (auto& slot : m_slots) {
    if (slot.clip.empty()) continue;
    if (auto* nested = dynamic_cast<ScrollView*>(slot.item.widget))
      nested->unpublish_for_adoption();
    else if (slot.item.widget == captured)
      slot.captured_before_adoption = true;
  }
}

auto ScrollView::accepts_viewport_wheel(const MouseEvent& mouse) const -> bool {
  return is_vertical_wheel(mouse) && viewport_rect().contains(mouse.x, mouse.y);
}

auto ScrollView::is_vertical_wheel(const MouseEvent& mouse) noexcept -> bool {
  return mouse.button == -1 && !mouse.pressed && !mouse.motion &&
         !mouse.scroll_left && !mouse.scroll_right &&
         mouse.scroll_up != mouse.scroll_down;
}

auto ScrollView::child_at(int x, int y, bool vertical_wheel) const
    -> const Slot* {
  for (const auto& slot : m_slots) {
    if (!slot.clip.contains(x, y)) continue;
    const int child_x = x - slot.clip.x;
    const int child_y = y - slot.clip.y;
    if (slot.item.widget->hit_test_tree(child_x, child_y)) return &slot;
    if (vertical_wheel) {
      const auto* nested = dynamic_cast<const ScrollView*>(slot.item.widget);
      if (nested && nested->viewport_rect().contains(child_x, child_y))
        return &slot;
    }
  }
  return nullptr;
}

auto ScrollView::hit_test(int x, int y) const -> bool {
  return current_layout() &&
         (m_bar_clip.contains(x, y) || child_at(x, y) != nullptr);
}

auto ScrollView::focus_member(std::size_t index) -> Widget* {
  if (index == 0) return m_bar_clip.empty() ? nullptr : &m_bar;
  const Slot& slot = m_slots[index - 1];
  return slot.clip.empty() ? nullptr : slot.item.widget;
}

auto ScrollView::focusable() const -> bool {
  return current_layout() && has_focus_target(FocusLayout::Published);
}

auto ScrollView::has_focus_target(FocusLayout layout) const -> bool {
  return !m_bar_clip.empty() ||
         std::ranges::any_of(m_slots, [layout](const Slot& slot) {
           return !slot.clip.empty() &&
                  member_focusable(*slot.item.widget, layout);
         });
}

auto ScrollView::member_focusable(const Widget& member, FocusLayout layout)
    -> bool {
  if (layout == FocusLayout::Prepared) {
    if (const auto* nested = dynamic_cast<const ScrollView*>(&member))
      return nested->has_focus_target(layout);
  }
  return member.focusable();
}

auto ScrollView::select_focus(Widget* widget, std::optional<bool> reverse)
    -> void {
  const bool changed = widget != m_focus;
  if (changed) {
    if (m_focus) {
      if (m_capture == m_focus) cancel_capture();
      m_focus->set_focused(false);
    }
    m_focus = widget;
    mark_dirty();
  } else if (!reverse.has_value()) {
    return;
  }
  if (!m_focus || !focused()) return;

  if (reverse.has_value()) {
    if (auto* nested = dynamic_cast<ScrollView*>(m_focus)) {
      nested->enter_focus(*reverse);
      if (nested->dirty()) mark_dirty();
      return;
    }
  }
  if (changed || !m_focus->focused()) m_focus->set_focused(true);
}

auto ScrollView::find_focus(bool reverse, Widget* after, FocusLayout layout)
    -> Widget* {
  bool passed_current = after == nullptr;
  for (std::size_t i = 0; i <= m_slots.size(); ++i) {
    auto* member = focus_member(reverse ? m_slots.size() - i : i);
    if (passed_current && member && member_focusable(*member, layout))
      return member;
    if (member == after) passed_current = true;
  }
  return nullptr;
}

auto ScrollView::advance_focus(bool reverse) -> bool {
  if (auto* next = find_focus(reverse, m_focus)) {
    select_focus(next, reverse);
    return true;
  }
  return false;
}

auto ScrollView::enter_focus(bool reverse) -> void {
  Widget::set_focused(true);
  if (current_layout()) select_focus(find_focus(reverse, nullptr), reverse);
}

auto ScrollView::focus_layout_pending() const -> bool {
  if (!current_layout()) return true;
  const auto* nested = dynamic_cast<const ScrollView*>(m_focus);
  return nested && nested->focus_layout_pending();
}

auto ScrollView::repair_focus(FocusLayout layout) -> bool {
  if (!focused()) return false;
  // Keep the selected path while an input event is waiting for a redraw.
  if (layout == FocusLayout::Published && focus_layout_pending()) return false;
  if (m_focus && member_focusable(*m_focus, layout)) {
    if (!m_focus->focused()) m_focus->set_focused(true);
  } else {
    select_focus(find_focus(false, nullptr, layout));
  }
  return true;
}

auto ScrollView::set_focused(bool focus) -> void {
  Widget::set_focused(focus);
  if (focus) {
    if (current_layout()) repair_focus();
  } else {
    cancel_capture();
    if (m_focus) m_focus->set_focused(false);
  }
}

auto ScrollView::forward_event(Widget& child, const Event& event) -> bool {
  const bool was_dirty = child.dirty();
  const bool handled = child.on_event(event);
  if (!was_dirty && child.dirty()) mark_dirty();
  return handled;
}

auto ScrollView::on_mouse(const MouseEvent& mouse) -> bool {
  const auto action = mouse.action();
  if (mouse.button == 0 &&
      (action == MouseAction::Drag || action == MouseAction::Release)) {
    if (!m_capture) return false;
    const auto slot = std::ranges::find_if(m_slots, [&](const Slot& candidate) {
      return candidate.item.widget == m_capture;
    });
    if (slot == m_slots.end() || !slot->clip.contains(mouse.x, mouse.y)) {
      cancel_capture();
      return true;
    }
    auto* root = m_capture;
    if (action == MouseAction::Release) m_capture = nullptr;
    forward_event(*root, translated(mouse, slot->clip));
    return true;
  }

  if (action == MouseAction::Wheel) {
    if (!is_vertical_wheel(mouse)) return false;
    if (m_viewport.contains(mouse.x, mouse.y)) {
      const auto* slot = child_at(mouse.x, mouse.y, true);
      if (slot &&
          forward_event(*slot->item.widget, translated(mouse, slot->clip)))
        return true;

      const Wide next = Wide{m_offset} + detail::wheel_delta(mouse.scroll_up);
      const Wide limit = std::max(0, m_height - m_drawn_rect.h);
      change_offset(static_cast<int>(std::clamp<Wide>(next, 0, limit)));
      return true; // Keep vertical wheel inside the visible viewport at a
                   // limit.
    }
  }

  const bool left_press = mouse.button == 0 && action == MouseAction::Press;
  if (left_press) cancel_capture();
  if (m_bar_clip.contains(mouse.x, mouse.y)) {
    if (left_press) select_focus(&m_bar);
    const bool handled = m_bar.on_event(mouse);
    change_offset(m_bar.offset());
    return handled;
  }
  const Slot* slot = child_at(mouse.x, mouse.y);
  if (!slot) return false;
  auto* root = slot->item.widget;
  if (left_press && root->focusable()) select_focus(root);
  const bool handled = forward_event(*root, translated(mouse, slot->clip));
  if (left_press && handled) m_capture = root;
  return handled;
}

auto ScrollView::on_event(const Event& event) -> bool {
  const auto* mouse = std::get_if<MouseEvent>(&event);
  const auto* key = std::get_if<KeyEvent>(&event);
  const bool traversal = key && key->key == Key::Tab && !key->ctrl &&
                         !key->alt && key->action != KeyAction::Release;
  if (std::holds_alternative<ResizeEvent>(event) || !current_layout()) {
    const bool captured_gesture = m_capture && mouse && mouse->button == 0 &&
                                  (mouse->action() == MouseAction::Drag ||
                                   mouse->action() == MouseAction::Release);
    invalidate_layout();
    return captured_gesture || (focused() && traversal);
  }
  m_capture = capture_recipient();
  if (mouse) {
    const bool handled = on_mouse(*mouse);
    // A nested recipient can end its capture while handling the event.
    m_capture = capture_recipient();
    return handled;
  }
  if (!key && !std::holds_alternative<PasteEvent>(event)) return false;
  if (key && key->action == KeyAction::Release) return false;
  if (key && key->key == Key::Escape && m_capture) {
    cancel_capture();
    return true;
  }
  // Pending layout gives no answer about the end of local traversal.
  if (!repair_focus()) return focused() && traversal;
  if (m_focus == &m_bar) {
    if (m_bar.on_event(event)) {
      change_offset(m_bar.offset());
      return true;
    }
  } else if (m_focus && forward_event(*m_focus, event)) {
    return true;
  }
  return traversal && advance_focus(key->shift);
}

auto ScrollView::on_tick(std::chrono::duration<double> dt) -> void {
  if (!current_layout()) return;
  for (const auto& slot : m_slots) {
    if (slot.clip.empty()) continue;
    auto& child = *slot.item.widget;
    const bool was_dirty = child.dirty();
    child.on_tick(dt);
    if (!was_dirty && child.dirty()) mark_dirty();
  }
}

auto ScrollView::reset_transient() -> void {
  // An explicit reset still reaches every visible child.
  auto* captured = std::exchange(m_capture, nullptr);
  if (captured) {
    captured->reset_transient();
    mark_dirty();
  }
  for (const auto& slot : m_slots) {
    if (slot.clip.empty() || slot.item.widget == captured) continue;
    auto& child = *slot.item.widget;
    const bool was_dirty = child.dirty();
    child.reset_transient();
    if (!was_dirty && child.dirty()) mark_dirty();
  }
}

auto ScrollView::on_theme_changed() -> void {
  if (const auto& theme = theme_snapshot())
    m_bar.set_theme(*theme);
  else
    m_bar.clear_theme();
}

} // namespace termforge
