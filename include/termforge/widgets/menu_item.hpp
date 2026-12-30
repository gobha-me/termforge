#pragma once

#include <functional>
#include <string>

namespace termforge {

// A row shared by MenuBar and ContextMenu. Disabled rows can be highlighted,
// but activation leaves the popup open and never invokes their action.
struct MenuItem {
  std::string label;
  std::function<void()> action;
  bool enabled{true};
};

} // namespace termforge
