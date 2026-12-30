#pragma once

#include <functional>
#include <string>

namespace termforge {

struct MenuItem {
  std::string label;
  std::function<void()> action;
};

} // namespace termforge
