#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <string>

#include "support/screen.hpp"
#include "termforge/core/renderer.hpp"
#include "termforge/drivers/fallback_driver.hpp"
#include "termforge/widgets/separator.hpp"

using namespace termforge;
using tfsupport::row_text;

TEST_CASE("Separator ignores empty and fully offscreen geometry",
          "[separator]") {
  Screen screen{4, 2};
  screen.write_text(0, 0, "stay", {}, {});
  screen.write_text(0, 1, "here", {}, {});
  Separator separator{"Hidden"};
  constexpr int far = std::numeric_limits<int>::max();

  for (const auto orientation :
       {ScrollOrientation::Horizontal, ScrollOrientation::Vertical}) {
    separator.set_orientation(orientation);
    for (const Rect rect :
         {Rect{0, 0, 0, 1}, Rect{0, 0, 1, 0}, Rect{0, 0, -1, 1},
          Rect{-4, 0, 4, 2}, Rect{0, -2, 4, 2}, Rect{far, 0, far, 2},
          Rect{0, far, 4, far}}) {
      CAPTURE(rect.x, rect.y, rect.w, rect.h);
      separator.set_geometry(rect);
      separator.mark_dirty();
      separator.draw(screen);
      CHECK_FALSE(separator.dirty());
      CHECK(row_text(screen, 0) == "stay");
      CHECK(row_text(screen, 1) == "here");
    }
  }

  Screen empty{0, 0};
  separator.set_geometry({0, 0, 4, 2});
  separator.mark_dirty();
  separator.draw(empty);
  CHECK_FALSE(separator.dirty());
  CHECK_FALSE(separator.focusable());
}

TEST_CASE("Separator keeps a full rule until its label fits", "[separator]") {
  Separator separator{"界XYZ"};
  CHECK(separator.orientation() == ScrollOrientation::Horizontal);
  Screen screen{8, 1};
  screen.write_text(0, 0, "........", {}, {});

  separator.set_geometry({1, 0, 1, 1});
  separator.draw(screen);
  CHECK(row_text(screen, 0) == ".─......");

  separator.set_geometry({1, 0, 5, 1});
  separator.draw(screen);
  CHECK(row_text(screen, 0) == ".─────..");

  separator.set_geometry({1, 0, 6, 1});
  separator.draw(screen);
  CHECK(row_text(screen, 0) == ".─ 界 ─.");
  CHECK(screen.text_at(4, 0) == tfsupport::kContinuation);

  separator.set_label("\x1b[2J\xCC\x81");
  CHECK(separator.dirty());
  separator.draw(screen);
  CHECK(row_text(screen, 0) == ".──────.");
}

TEST_CASE("Separator sanitizes before fitting Unicode labels", "[separator]") {
  Separator separator;
  separator.set_style(BorderStyle::Heavy);
  separator.set_label("\033[31m界e\xCC\x81\xC2\x9B"
                      "2JZ\a");
  CHECK(separator.label() == "界e\xCC\x81Z");
  Screen screen{7, 1};
  separator.set_geometry({0, 0, 7, 1});
  separator.draw(screen);
  CHECK(row_text(screen, 0) == "━ 界e\xCC\x81 ━");
  CHECK(screen.text_at(4, 0) == "e\xCC\x81");
}

TEST_CASE("Separator clips anchored rules and labels at the screen edges",
          "[separator]") {
  Separator separator{"界A"};
  Screen screen{9, 3};

  separator.set_geometry({-4, 0, 9, 1});
  separator.draw(screen);
  CHECK(row_text(screen, 0, 0, 5) == " A ──");
  CHECK(screen.text_at(0, 0) == " ");

  separator.set_geometry({5, 0, 9, 1});
  separator.draw(screen);
  CHECK(row_text(screen, 0, 5, 4) == "──  ");
  CHECK(screen.text_at(8, 0) == " ");

  separator.set_geometry({-5, -1, std::numeric_limits<int>::max(), 3});
  separator.draw(screen);
  CHECK(row_text(screen, 0) == "─────────");
  CHECK(row_text(screen, 1) == "         ");

  separator.set_orientation(ScrollOrientation::Vertical);
  separator.set_style(BorderStyle::Double);
  separator.set_geometry({3, -2, 2, 5});
  separator.draw(screen);
  CHECK(row_text(screen, 0, 3, 2) == "界");
  CHECK(row_text(screen, 1, 3, 2) == "║ ");
  CHECK(row_text(screen, 2, 3, 2) == "║ ");
  CHECK(screen.text_at(2, 0) == "─");
  CHECK(screen.text_at(5, 0) == "─");

  separator.set_label("A");
  separator.set_geometry({3, 0, 2, 2});
  separator.draw(screen);
  CHECK(row_text(screen, 0, 3, 2) == "║ ");
  CHECK(row_text(screen, 1, 3, 2) == "║ ");
}

TEST_CASE("Separator draws ASCII on the colorless driver", "[separator]") {
  Theme theme;
  theme.glyphs = BorderStyle::Ascii;
  theme.muted = {12, 34, 56};
  theme.content_bg = {60, 70, 80};
  Separator separator{"Net"};
  separator.set_theme(theme);
  separator.set_geometry({0, 0, 9, 2});
  Screen screen{9, 3};
  separator.draw(screen);
  CHECK(screen.at(0, 0).fg == theme.muted);
  CHECK(screen.at(0, 1).bg == theme.content_bg);
  CHECK(row_text(screen, 0) == "-- Net --");
  CHECK(row_text(screen, 1) == "         ");

  FallbackDriver driver;
  std::string bytes;
  driver.set_output(&bytes);
  Renderer renderer{driver};
  renderer.present(screen);
  renderer.flush();
  CHECK(bytes.find("-- Net --") != std::string::npos);
  CHECK(bytes.find('m') == std::string::npos);

  separator.set_label("");
  separator.set_orientation(ScrollOrientation::Vertical);
  separator.set_geometry({0, 0, 9, 3});
  separator.set_style(BorderStyle::Ascii);
  separator.set_colors({1, 2, 3}, {4, 5, 6});
  separator.clear_theme();
  separator.draw(screen);
  CHECK(row_text(screen, 0) == "    |    ");
  CHECK(row_text(screen, 1) == "    |    ");
  CHECK(row_text(screen, 2) == "    |    ");
  CHECK(screen.at(4, 1).fg == Rgb{1, 2, 3});
  CHECK(screen.at(0, 1).bg == Rgb{4, 5, 6});
}
