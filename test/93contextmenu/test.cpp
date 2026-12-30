#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <memory>
#include <string>

#include "support/events.hpp"
#include "support/screen.hpp"
#include "termforge/core/renderer.hpp"
#include "termforge/drivers/fallback_driver.hpp"
#include "termforge/widgets/context_menu.hpp"
#include "termforge/widgets/menu_bar.hpp"

using namespace termforge;
using namespace tfsupport;

TEST_CASE("ContextMenu clamps extreme anchors and stays inert on a zero grid",
          "[contextmenu]") {
  ContextMenu menu;
  menu.open_at(0, 0);
  CHECK_FALSE(menu.is_open());

  int calls = 0;
  menu.set_items({{"A", [&] { ++calls; }}, {"Longer", [&] { ++calls; }}});
  menu.set_style(BorderStyle::Ascii);
  menu.open_at(std::numeric_limits<int>::max(),
               std::numeric_limits<int>::min());
  REQUIRE(menu.is_open());
  CHECK_FALSE(menu.hit_test(0, 0));
  CHECK(menu.on_event(key(Key::Enter)));

  Screen screen{0, 3};
  menu.draw(screen);
  CHECK(menu.rect().empty());
  CHECK(menu.on_event(key(Key::Enter)));
  screen.resize(3, 0);
  menu.draw(screen);
  CHECK(menu.rect().empty());
  CHECK(menu.on_event(key(Key::Enter)));
  CHECK(calls == 0);

  screen.resize(1, 1);
  menu.draw(screen);
  CHECK(menu.rect() == Rect{0, 0, 1, 1});
  CHECK(screen.text_at(0, 0) == "*");
  CHECK(menu.hit_test(0, 0));
  CHECK_FALSE(menu.hit_test(1, 0));
  CHECK_FALSE(menu.hit_test(0, 1));

  screen.resize(12, 5);
  menu.open_at(std::numeric_limits<int>::max(),
               std::numeric_limits<int>::max());
  menu.draw(screen);
  CHECK(menu.rect() == Rect{4, 3, 8, 2});
  CHECK_FALSE(menu.hit_test(3, 4));
  CHECK(menu.hit_test(11, 4));
}

TEST_CASE("ContextMenu measures sanitized Unicode and clips whole glyphs",
          "[contextmenu]") {
  ContextMenu menu;
  menu.set_items({{"\x1b[31m界e\u0301\x1b[0m", {}}});
  menu.set_style(BorderStyle::Ascii);
  menu.open_at(3, 1);

  Screen screen{10, 3};
  screen.write_text(0, 1, "0123456789", theme::kFg, theme::kBg);
  menu.draw(screen);
  CHECK(menu.rect() == Rect{3, 1, 5, 1});
  CHECK(row_text(screen, 1) == "012*界e\u0301 89");
  CHECK_FALSE(menu.hit_test(8, 1));

  Screen narrow{3, 1};
  menu.draw(narrow);
  CHECK(menu.rect() == Rect{0, 0, 3, 1});
  CHECK(row_text(narrow, 0) == "*  ");
}

TEST_CASE("ContextMenu keyboard navigation reveals clipped and disabled rows",
          "[contextmenu]") {
  int activated = 0;
  ContextMenu menu;
  menu.set_style(BorderStyle::Ascii);
  menu.set_items({{"First", [&] { activated = 1; }},
                  {"Blocked", [&] { activated = 2; }, false},
                  {"Third", [&] { activated = 3; }},
                  {"Last", [&] { activated = 4; }}});
  Screen screen{10, 2};
  menu.open_at(0, 0);
  menu.draw(screen);
  CHECK(screen.text_at(0, 0) == "*");
  CHECK(screen.text_at(0, 1) == "-");

  CHECK(menu.on_event(key(Key::Down, 0, false, KeyAction::Repeat)));
  CHECK(menu.on_event(key(Key::Enter)));
  CHECK(activated == 0);
  REQUIRE(menu.is_open());
  menu.draw(screen);
  CHECK(screen.text_at(0, 1) == "x");
  CHECK((screen.at(0, 1).attrs & Attr::Dim) == Attr::Dim);

  CHECK(menu.on_event(key(Key::End)));
  menu.draw(screen);
  CHECK(row_text(screen, 1).starts_with("*Last"));
  CHECK(menu.on_event(key(Key::Home)));
  menu.draw(screen);
  CHECK(row_text(screen, 0).starts_with("*First"));
  CHECK(menu.on_event(key(Key::Up)));
  CHECK_FALSE(menu.on_event(release(Key::Enter)));
  CHECK(menu.on_event(key(Key::Enter, 0, false, KeyAction::Repeat)));
  CHECK(activated == 0);
  CHECK(menu.on_event(key(Key::Enter)));
  CHECK(activated == 1);
  CHECK_FALSE(menu.is_open());
  CHECK_FALSE(menu.hit_test(0, 0));
  CHECK_FALSE(menu.on_event(key(Key::Enter)));
}

TEST_CASE("ContextMenu click and hover resolve the painted scroll window",
          "[contextmenu]") {
  int activated = 0;
  ContextMenu menu;
  menu.set_items({{"First", [&] { activated = 1; }},
                  {"Blocked", [&] { activated = 2; }, false},
                  {"Third", [&] { activated = 3; }}});
  Screen screen{12, 2};
  menu.open_at(1, 0);
  menu.draw(screen);

  CHECK(menu.on_event(wheel(1, 0)));
  // The next frame starts at Blocked, but the bottom row still shows Blocked.
  CHECK(menu.on_event(press(1, 1)));
  CHECK(activated == 0);
  REQUIRE(menu.is_open());
  menu.draw(screen);
  CHECK(menu.on_event(horizontal_wheel(1, 1)));
  CHECK(menu.on_event(drag(1, 1)));
  CHECK(menu.on_event(press(1, 1, 2)));
  CHECK(menu.on_event(key(Key::Enter)));
  CHECK(activated == 0);
  REQUIRE(menu.is_open());
  CHECK(menu.on_event(motion(1, 1)));
  CHECK(menu.on_event(key(Key::Enter)));
  CHECK(activated == 3);

  activated = 0;
  menu.open_at(1, 0);
  menu.draw(screen);
  CHECK(menu.on_event(wheel(1, 0)));
  menu.draw(screen);
  CHECK(menu.on_event(press(1, 1)));
  CHECK(activated == 3);
  CHECK_FALSE(menu.is_open());
}

TEST_CASE("ContextMenu dismisses click-away and declines unrelated input",
          "[contextmenu]") {
  int calls = 0;
  ContextMenu menu;
  menu.set_items({{"Action", [&] { ++calls; }}});
  Screen screen{20, 5};
  menu.open_at(1, 1);
  menu.draw(screen);

  CHECK_FALSE(menu.on_event(key(Key::Tab)));
  CHECK_FALSE(
      menu.on_event(KeyEvent{.key = Key::Char, .ch = U'c', .ctrl = true}));
  CHECK_FALSE(menu.on_event(motion(0, 0)));
  CHECK_FALSE(menu.on_event(wheel(0, 0)));
  CHECK_FALSE(menu.on_event(MouseEvent{.x = 0, .y = 0, .button = 0}));
  REQUIRE(menu.is_open());
  CHECK(menu.on_event(press(0, 0)));
  CHECK_FALSE(menu.is_open());
  CHECK_FALSE(menu.on_event(press(0, 0)));

  menu.open_at(1, 1);
  menu.draw(screen);
  CHECK_FALSE(menu.on_event(ResizeEvent{4, 2}));
  CHECK_FALSE(menu.hit_test(1, 1));
  CHECK(menu.on_event(key(Key::Enter)));
  CHECK(calls == 0);
  CHECK(menu.on_event(key(Key::Escape)));
  CHECK_FALSE(menu.is_open());

  menu.open_at(1, 1);
  menu.draw(screen);
  menu.set_items({{"Replacement", [&] { ++calls; }}});
  CHECK_FALSE(menu.hit_test(1, 1));
  CHECK_FALSE(menu.on_event(press(1, 1)));
  CHECK(calls == 0);
  menu.open_at(1, 1);
  menu.reset_transient();
  CHECK_FALSE(menu.is_open());
}

TEST_CASE("ContextMenu detaches its callback and closes before invocation",
          "[contextmenu]") {
  auto menu = std::make_unique<ContextMenu>();
  int calls = 0;
  Screen screen{24, 5};
  menu->set_items({{"Replace", [&] {
                      REQUIRE_FALSE(menu->is_open());
                      CHECK_FALSE(menu->hit_test(0, 0));
                      menu->set_items({{"Destroy", [&] {
                                          CHECK_FALSE(menu->is_open());
                                          menu.reset();
                                          ++calls;
                                        }}});
                      menu->open_at(5, 2);
                      ++calls;
                    }}});
  menu->open_at(0, 0);
  menu->draw(screen);
  CHECK(menu->on_event(key(Key::Enter)));
  REQUIRE(menu->is_open());
  CHECK_FALSE(menu->hit_test(0, 0));
  menu->draw(screen);
  CHECK(menu->on_event(press(5, 2)));
  CHECK_FALSE(menu);
  CHECK(calls == 2);
}

TEST_CASE("Menu actions show disabled and selected states without color",
          "[contextmenu][menubar]") {
  int calls = 0;
  MenuBar bar;
  bar.set_style(BorderStyle::Ascii);
  bar.set_geometry({0, 0, 12, 1});
  bar.set_menus(
      {{"File", {{"Blocked", [&] { ++calls; }, false}, {"Blank", {}}}}});
  REQUIRE(bar.on_event(key(Key::Down)));
  Screen screen{20, 4};
  bar.draw(screen);
  CHECK(screen.text_at(0, 1) == "x");
  CHECK(bar.on_event(press(0, 1)));
  CHECK(bar.on_event(key(Key::Enter)));
  CHECK(calls == 0);
  REQUIRE(bar.dropdown_open());
  CHECK(bar.on_event(key(Key::Down)));
  CHECK(bar.on_event(key(Key::Enter)));
  CHECK_FALSE(bar.dropdown_open());

  ContextMenu menu;
  menu.set_style(BorderStyle::Ascii);
  menu.set_items({{"Run", {}}, {"Blocked", [&] { ++calls; }, false}});
  menu.open_at(0, 0);
  screen.clear();
  menu.draw(screen);
  std::string wire;
  FallbackDriver driver;
  driver.set_output(&wire);
  Renderer renderer{driver};
  renderer.present(screen);
  renderer.flush();
  CHECK(wire.find("*Run") != std::string::npos);
  CHECK(wire.find("-Blocked") != std::string::npos);
  CHECK(all_seven_bit(wire));
}
