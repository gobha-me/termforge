#pragma once

#include <algorithm>
#include <span>
#include <string_view>

#include "termforge/widgets/detail/dropdown.hpp"
#include "termforge/widgets/menu_item.hpp"

namespace termforge::detail {

inline auto sanitize_menu_items(std::span<MenuItem> items) -> void {
  for (auto& item : items)
    item.label = Screen::sanitize(item.label);
}

inline auto menu_items_width(std::span<const MenuItem> items, int padding)
    -> int {
  int width = 0;
  for (const auto& item : items)
    width = std::max(width, display_width(item.label) + padding);
  return width;
}

inline auto navigate_menu_items(Key key, int count, int visible, int& selected,
                                int& scroll) -> bool {
  switch (key) {
    case Key::Up: selected = std::max(0, selected - 1); break;
    case Key::Down: selected = std::min(count - 1, selected + 1); break;
    case Key::Home: selected = 0; break;
    case Key::End: selected = count - 1; break;
    default: return false;
  }
  scroll = dropdown_reveal(scroll, selected, count, visible);
  return true;
}

template <typename Close>
auto activate_menu_item(std::span<const MenuItem> items, int index, Close close)
    -> void {
  if (index < 0 || static_cast<std::size_t>(index) >= items.size()) return;
  const auto& item = items[static_cast<std::size_t>(index)];
  if (!item.enabled) return;
  // The action may replace the list, reopen it, or destroy its owner.
  auto action = item.action;
  close();
  if (action) action();
}

} // namespace termforge::detail
