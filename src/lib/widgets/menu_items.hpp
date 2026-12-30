#pragma once

#include <algorithm>
#include <vector>

#include "termforge/widgets/detail/dropdown.hpp"

namespace termforge::detail {

template <typename Item>
auto sanitize_menu_items(std::vector<Item>& items) -> void {
  for (auto& item : items)
    item.label = Screen::sanitize(item.label);
}

template <typename Item>
auto menu_items_width(const std::vector<Item>& items, int padding) -> int {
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

template <typename Item, typename Close>
auto activate_menu_item(const std::vector<Item>& items, int index, Close close,
                        bool Item::* enabled = nullptr) -> void {
  if (index < 0 || static_cast<std::size_t>(index) >= items.size()) return;
  const auto& item = items[static_cast<std::size_t>(index)];
  if (enabled && !(item.*enabled)) return;
  // The action may replace the list, reopen it, or destroy its owner.
  auto action = item.action;
  close();
  if (action) action();
}

} // namespace termforge::detail
