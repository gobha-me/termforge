#include "termforge/widgets/context_menu.hpp"

#include <algorithm>
#include <utility>

#include "menu_items.hpp"

namespace termforge {

namespace {
constexpr int kLabelPad = 1;
} // namespace

auto ContextMenu::set_items(std::vector<Item> items) -> void {
  detail::sanitize_menu_items(items);
  m_width = detail::menu_items_width(items, kLabelPad + 1);
  close();
  m_items = std::move(items);
}

auto ContextMenu::open_at(int x, int y) -> void {
  if (m_items.empty()) return;
  m_anchor_x = x;
  m_anchor_y = y;
  m_selected = 0;
  m_scroll = 0;
  clear_paint();
  mark_dirty();
}

auto ContextMenu::close() -> void {
  if (!is_open()) return;
  m_selected = -1;
  clear_paint();
  mark_dirty();
}

auto ContextMenu::clear_paint() -> void {
  m_paint.clear();
  set_geometry({});
}

auto ContextMenu::set_style(BorderStyle style) -> void {
  m_style = style;
  mark_dirty();
}

auto ContextMenu::draw(Screen& screen) -> void {
  if (!is_open() || screen.cols() == 0 || screen.rows() == 0) {
    clear_paint();
    clear_dirty();
    return;
  }

  const int count = static_cast<int>(m_items.size());
  const int width = std::min(m_width, screen.cols());
  const int height = std::min(count, screen.rows());
  const Rect painted{std::clamp(m_anchor_x, 0, screen.cols() - width),
                     std::clamp(m_anchor_y, 0, screen.rows() - height), width,
                     height};
  m_scroll = detail::dropdown_reveal(m_scroll, m_selected, count, height);
  detail::draw_dropdown_rows(
      screen, painted, count, m_selected, m_scroll, kLabelPad,
      theme_color(&Theme::surface_fg, theme::kDropdownFg),
      theme_color(&Theme::surface_bg, theme::kDropdownBg),
      theme_color(&Theme::selection_fg, theme::kFocusFg),
      theme_color(&Theme::selection_bg, theme::kFocusBg),
      mark_glyphs(m_style.value_or(theme_glyphs(BorderStyle::Single))),
      [this](int i) -> const std::string& {
        return m_items[static_cast<std::size_t>(i)].label;
      },
      theme_snapshot() ? Attr::Bold : Attr::None,
      [this](int i) { return m_items[static_cast<std::size_t>(i)].enabled; });
  m_paint.record(painted, m_scroll);
  set_geometry(painted);
  clear_dirty();
}

auto ContextMenu::hit_test(int x, int y) const -> bool {
  return m_paint.contains(x, y);
}

auto ContextMenu::handle_mouse(const MouseEvent& mouse) -> bool {
  const auto action = mouse.action();
  if (!hit_test(mouse.x, mouse.y)) {
    if (action != MouseAction::Press) return false;
    close();
    return true;
  }

  const int count = static_cast<int>(m_items.size());
  const auto wheel = detail::dropdown_wheel(mouse, is_open(), *this, m_scroll,
                                            m_selected, count, m_paint.rect.h);
  if (wheel != detail::WheelResult::Declined) {
    if (wheel == detail::WheelResult::Scrolled) mark_dirty();
    return true;
  }

  if (action == MouseAction::Move ||
      (action == MouseAction::Press && mouse.button == 0)) {
    const int item = m_paint.item_at(count, mouse.y);
    if (action == MouseAction::Press) {
      detail::activate_menu_item(
          m_items, item, [this] { close(); }, &Item::enabled);
    } else if (item != m_selected) {
      m_selected = item;
      mark_dirty();
    }
  }
  return true;
}

auto ContextMenu::on_event(const Event& ev) -> bool {
  if (!is_open()) return false;
  if (std::holds_alternative<ResizeEvent>(ev)) {
    clear_paint();
    mark_dirty();
    return false;
  }
  if (const auto* mouse = std::get_if<MouseEvent>(&ev))
    return handle_mouse(*mouse);

  const auto* key = std::get_if<KeyEvent>(&ev);
  if (!key || key->action == KeyAction::Release || key->ctrl || key->alt ||
      key->shift)
    return false;

  if (key->key == Key::Escape || key->key == Key::Enter) {
    if (key->action == KeyAction::Press) {
      if (key->key == Key::Escape)
        close();
      else if (m_paint.valid)
        detail::activate_menu_item(
            m_items, m_selected, [this] { close(); }, &Item::enabled);
    }
    return true;
  }
  if (!detail::navigate_menu_items(key->key, static_cast<int>(m_items.size()),
                                   m_paint.rect.h, m_selected, m_scroll))
    return false;
  mark_dirty();
  return true;
}

} // namespace termforge
