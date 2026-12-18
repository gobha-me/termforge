#include "termforge/core/renderer.hpp"
#include "termforge/core/screen.hpp"
#include "termforge/drivers/ansi_rgb_driver.hpp"
#include <catch2/catch_test_macros.hpp>

#include <string>
#include <string_view>

TEST_CASE(
    "Renderer: a column shrink repaints a clipped wide glyph as a styled space",
    "[renderer][resize-415]") {
  using namespace termforge;

  constexpr std::string_view wide = "界";
  constexpr Rgb fg{17, 31, 47};
  constexpr Rgb bg{53, 67, 79};
  constexpr Attr attrs = Attr::Bold | Attr::Underline;
  constexpr std::string_view styled_edge =
      "\033[0m\033[1m\033[4m\033[38;2;17;31;47m\033[48;2;53;67;79m";
  std::string out;
  AnsiRgbDriver driver;
  driver.set_output(&out);
  Renderer renderer{driver};
  Screen screen{3, 1};
  REQUIRE(screen.write_text(0, 0, "A", {}, {}) == 1);
  REQUIRE(screen.write_text(1, 0, wide, fg, bg, attrs) == 2);
  renderer.present(screen);
  renderer.flush();
  REQUIRE(out.ends_with(std::string{styled_edge} + std::string{wide}));
  REQUIRE(out.find('\0') == std::string::npos);

  out.clear();
  screen.resize(2, 1);
  renderer.present(screen);
  renderer.flush();

  // The repaint starts at column 1. The ordinary glyph advances the cursor
  // to the final column, where the styled edge cell follows it.
  const std::string prefix =
      "\033[1;1H\033[0m\033[38;2;0;0;0m\033[48;2;0;0;0mA";
  CHECK(out == prefix + std::string{styled_edge} + " ");
  CHECK(out.find(wide) == std::string::npos);

  out.clear();
  renderer.present(screen);
  renderer.flush();
  CHECK(out.empty());
}
