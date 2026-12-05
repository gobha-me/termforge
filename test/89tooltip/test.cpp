#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <limits>
#include <memory>
#include <string>
#include <variant>

#include "support/events.hpp"
#include "support/screen.hpp"
#include "support/terminal_grid.hpp"
#include "termforge/core/app.hpp"
#include "termforge/core/renderer.hpp"
#include "termforge/drivers/fallback_driver.hpp"
#include "termforge/widgets/button.hpp"
#include "termforge/widgets/focus_ring.hpp"
#include "termforge/widgets/tooltip.hpp"

using namespace termforge;
using namespace std::chrono_literals;

namespace {

using tfsupport::row_text;

// Replay the documented caller order with actual widget routing and a fresh
// app-owned backdrop. No live TTY or sleeps, and no example main() execution.
auto backdrop(Screen& screen) -> void {
  for (int y = 0; y < screen.rows(); ++y)
    screen.write_text(0, y,
                      std::string(static_cast<std::size_t>(screen.cols()), '.'),
                      theme::kFg, theme::kBg);
}

auto paint(Tooltip& tip, Screen& screen) -> void {
  backdrop(screen);
  tip.draw(screen);
}

auto check_unchanged(const Screen& screen) -> void {
  for (int y = 0; y < screen.rows(); ++y) {
    CHECK(row_text(screen, y) ==
          std::string(static_cast<std::size_t>(screen.cols()), '.'));
    for (int x = 0; x < screen.cols(); ++x) {
      CHECK(screen.at(x, y).fg == theme::kFg);
      CHECK(screen.at(x, y).bg == theme::kBg);
    }
  }
}

class Router final : public App {
 public:
  auto route(const Event& event, Button& first, Button& second, Tooltip& tip)
      -> bool {
    return route_mouse(std::get<MouseEvent>(event), {&first, &second, &tip});
  }

 protected:
  auto on_render(Screen&) -> void override {}
};

} // namespace

TEST_CASE("Tooltip hover uses delivered finite time and reports repaint edges",
          "[tooltip][timing]") {
  Tooltip tip{"Help"};
  Screen screen{10, 3};
  tip.set_geometry({1, 0, 3, 1});
  CHECK(tip.hover_delay() == 500ms);
  paint(tip, screen);
  check_unchanged(screen);
  CHECK_FALSE(tip.dirty());

  tip.on_tick(10s); // elapsed time before any hover is irrelevant
  CHECK_FALSE(tip.on_event(tfsupport::motion(1, 0)));
  CHECK(tip.hover_pending());
  tip.on_tick(250ms);
  paint(tip, screen);
  check_unchanged(screen);

  using Seconds = std::chrono::duration<double>;
  for (const double dt : {0.0, -10.0, std::numeric_limits<double>::infinity(),
                          -std::numeric_limits<double>::infinity(),
                          std::numeric_limits<double>::quiet_NaN()}) {
    tip.on_tick(Seconds{dt});
    CHECK(tip.hover_pending());
    CHECK_FALSE(tip.dirty());
  }
  CHECK_FALSE(tip.on_event(tfsupport::motion(3, 0)));
  tip.on_tick(250ms); // motion inside the same anchor must not restart dwell
  CHECK_FALSE(tip.hover_pending());
  CHECK(tip.dirty());
  paint(tip, screen);
  CHECK(row_text(screen, 1) == ".[Help]...");
  CHECK(row_text(screen, 0) == "..........");
  CHECK_FALSE(tip.dirty());
  tip.on_tick(10s);
  CHECK_FALSE(tip.dirty());

  CHECK_FALSE(tip.on_event(tfsupport::motion(4, 0))); // exclusive right edge
  CHECK(tip.dirty());
  CHECK_FALSE(tip.hover_pending());
  paint(tip, screen);
  check_unchanged(screen);
  tip.on_tick(10s);
  paint(tip, screen);
  check_unchanged(screen);
}

TEST_CASE("Tooltip clamps delay and reevaluates an existing dwell",
          "[tooltip][timing]") {
  Tooltip tip{"Hi"};
  Screen screen{6, 2};
  tip.set_geometry({0, 0, 1, 1});
  tip.set_hover_delay(std::chrono::milliseconds::max());
  CHECK(tip.hover_delay() == 5000ms);
  CHECK_FALSE(tip.on_event(tfsupport::motion(0, 0)));
  tip.on_tick(4s);
  paint(tip, screen);
  check_unchanged(screen);
  CHECK(tip.hover_pending());

  tip.set_hover_delay(4000ms);
  CHECK(tip.dirty());
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "[Hi]..");
  tip.set_hover_delay(5000ms);
  CHECK(tip.hover_pending());
  CHECK(tip.dirty());
  paint(tip, screen);
  check_unchanged(screen);
  tip.on_tick(
      std::chrono::duration<double>{std::numeric_limits<double>::max()});
  CHECK(tip.dirty());
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "[Hi]..");

  tip.reset_transient();
  tip.set_hover_delay(std::chrono::milliseconds::min());
  CHECK(tip.hover_delay() == 0ms);
  paint(tip, screen);
  check_unchanged(screen);
  CHECK_FALSE(tip.on_event(tfsupport::motion(0, 0)));
  CHECK_FALSE(tip.hover_pending());
  CHECK(tip.dirty());
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "[Hi]..");
}

TEST_CASE("Tooltip cancels hover on non-motion input and resize",
          "[tooltip][mouse]") {
  const Event cancellations[] = {
      tfsupport::motion(0, 0), tfsupport::press(1, 0),
      tfsupport::drag(1, 0),   MouseEvent{.x = 1, .y = 0},
      tfsupport::wheel(1, 0),  tfsupport::horizontal_wheel(1, 0),
      ResizeEvent{10, 3}};
  for (const auto& event : cancellations) {
    Tooltip tip{"Hi"};
    tip.set_geometry({1, 0, 2, 1});
    Screen screen{10, 3};

    // Cancel both a pending dwell and an already visible popup.
    for (const auto elapsed : {250ms, 500ms}) {
      CHECK_FALSE(tip.on_event(tfsupport::motion(1, 0)));
      tip.on_tick(elapsed);
      paint(tip, screen);
      CHECK(tip.hover_pending() == (elapsed == 250ms));
      CHECK(row_text(screen, 1) ==
            (elapsed == 250ms ? ".........." : ".[Hi]....."));
      CHECK_FALSE(tip.on_event(event));
      CHECK_FALSE(tip.hover_pending());
      if (elapsed == 500ms) CHECK(tip.dirty());
      tip.on_tick(10s);
      paint(tip, screen);
      check_unchanged(screen);
    }
  }
}

TEST_CASE("Tooltip focus and hover are independent visibility sources",
          "[tooltip][keyboard][mouse]") {
  Tooltip tip{"Help"};
  tip.set_geometry({0, 0, 2, 1});
  Screen screen{8, 2};
  tip.set_focused(true);
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "[Help]..");
  CHECK_FALSE(tip.focusable());
  CHECK_FALSE(tip.hit_test(0, 0));
  CHECK_FALSE(tip.hit_test(2, 1));
  CHECK_FALSE(tip.hit_test_tree(2, 1));

  CHECK_FALSE(tip.on_event(tfsupport::motion(1, 0)));
  tip.on_tick(500ms);
  tip.set_focused(false);
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "[Help]..");
  tip.set_focused(true);
  CHECK_FALSE(tip.on_event(tfsupport::key(Key::Escape)));
  tip.reset_transient();
  tip.reset_transient();
  CHECK(tip.focused());
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "[Help]..");
  tip.set_focused(false);
  paint(tip, screen);
  check_unchanged(screen);
  CHECK(tip.text() == "Help");
  CHECK(tip.rect() == Rect{0, 0, 2, 1});
  CHECK_FALSE(tip.dirty());
  tip.reset_transient();
  CHECK_FALSE(tip.dirty());
}

TEST_CASE("Tooltip moving an anchor cancels an existing dwell",
          "[tooltip][geometry]") {
  Tooltip tip{"Hi"};
  Screen screen{10, 3};
  tip.set_geometry({1, 0, 2, 1});
  CHECK_FALSE(tip.on_event(tfsupport::motion(1, 0)));
  tip.on_tick(500ms);
  paint(tip, screen);
  CHECK(row_text(screen, 1) == ".[Hi].....");

  tip.set_geometry({2, 0, 2, 1});
  paint(tip, screen); // layout changes happen in render, after the tick
  check_unchanged(screen);
  tip.on_tick(5s);
  paint(tip, screen);
  check_unchanged(screen);
  CHECK_FALSE(tip.on_event(tfsupport::motion(2, 0)));
  tip.on_tick(250ms);
  tip.set_geometry({2, 1, 2, 1});
  tip.on_tick(500ms);
  CHECK_FALSE(tip.hover_pending());
  paint(tip, screen);
  check_unchanged(screen);
  CHECK_FALSE(tip.on_event(tfsupport::motion(2, 1)));
  tip.on_tick(500ms);
  paint(tip, screen);
  CHECK(row_text(screen, 2) == "..[Hi]....");
}

TEST_CASE("Tooltip cannot revive dwell when geometry leaves and returns",
          "[tooltip][geometry][regression]") {
  Tooltip tip{"Hi"};
  Screen screen{8, 3};
  const Rect original{1, 0, 2, 1};
  tip.set_geometry(original);
  CHECK_FALSE(tip.on_event(tfsupport::motion(1, 0)));
  tip.on_tick(500ms);
  paint(tip, screen);
  REQUIRE(row_text(screen, 1) == ".[Hi]...");

  // An app may relayout twice before submitting its next frame. Changing the
  // anchor invalidates the old pointer observation even if the final layout
  // happens to contain exactly the same rectangle as the original.
  tip.set_geometry({2, 0, 2, 1});
  tip.set_geometry(original);
  paint(tip, screen);
  check_unchanged(screen);
  tip.on_tick(5s);
  paint(tip, screen);
  check_unchanged(screen);
  CHECK_FALSE(tip.on_event(tfsupport::motion(1, 0)));
  CHECK(tip.hover_pending());
}

TEST_CASE("Tooltip clips adjacent placement and never paints over anchor",
          "[tooltip][geometry][failure]") {
  Tooltip tip{"Hi"};
  tip.set_focused(true);
  Screen screen{8, 3};

  tip.set_geometry({7, 0, 5, 1}); // clipped right, shifted left to fit
  paint(tip, screen);
  CHECK(row_text(screen, 0) == "........");
  CHECK(row_text(screen, 1) == "....[Hi]");
  CHECK(row_text(screen, 2) == "........");

  tip.set_geometry({-2, 2, 4, 4}); // bottom edge: use row above
  paint(tip, screen);
  CHECK(row_text(screen, 0) == "........");
  CHECK(row_text(screen, 1) == "[Hi]....");
  CHECK(row_text(screen, 2) == "........");

  constexpr int hi = std::numeric_limits<int>::max();
  for (const Rect rect :
       {Rect{}, Rect{1, 1, 0, 2}, Rect{1, 1, 2, -1}, Rect{-3, 0, 3, 1},
        Rect{8, 0, 2, 1}, Rect{0, -3, 2, 3}, Rect{0, 3, 2, 1},
        Rect{hi, hi, hi, hi}, Rect{2, 0, 2, 3}}) {
    tip.set_geometry(rect);
    paint(tip, screen);
    check_unchanged(screen);
  }

  tip.set_geometry({0, 0, 1, 1});
  for (const auto extent : {Extent{0, 2}, Extent{2, 0}, Extent{1, 1}}) {
    Screen tiny{extent.w, extent.h};
    paint(tip, tiny);
    check_unchanged(tiny);
  }
}

TEST_CASE("Tooltip owns sanitized Unicode and fits display columns",
          "[tooltip][text]") {
  std::string label{"A\n界é"};
  Tooltip tip{label};
  label.assign("changed");
  CHECK(tip.text() == "A界é");
  tip.set_text("A\t界é");
  CHECK(tip.text() == "A 界é"); // ordinary Strip policy normalizes tabs
  tip.set_text("A\x1b[0m界é");
  CHECK(tip.text() == "A界é");
  tip.set_geometry({0, 0, 1, 1});
  tip.set_focused(true);

  Screen screen{5, 2};
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "[A界]");
  CHECK(screen.text_at(3, 1) == tfsupport::kContinuation);

  screen.resize(4, 2);
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "[A]."); // no split wide glyph

  screen.resize(3, 2);
  paint(tip, screen);
  CHECK(row_text(screen, 1) == "A界"); // tiny grids drop brackets
  screen.resize(1, 2);
  tip.set_text("界");
  paint(tip, screen);
  check_unchanged(screen); // first glyph cannot fit

  screen.resize(100, 2);
  tip.set_text(std::string(200, 'x'));
  paint(tip, screen);
  CHECK(row_text(screen, 1) ==
        "[" + std::string(78, 'x') + "]" + std::string(20, '.'));
  for (const std::string empty : {"", "\r\n", "\x1b[0m"}) {
    tip.set_text(empty);
    CHECK(tip.text().empty());
    paint(tip, screen);
    check_unchanged(screen);
  }
}

TEST_CASE("Tooltip remains non-modal during keyboard and mouse journeys",
          "[tooltip][keyboard][mouse][lifetime]") {
  Router app;
  auto anchor = std::make_unique<Button>("Add");
  Button second{"Reset"};
  Tooltip tip{"Add one"};
  FocusRing ring;
  anchor->set_geometry({0, 0, 8, 1});
  second.set_geometry({0, 1, 8, 1});
  tip.set_geometry(anchor->rect());
  ring.add(anchor.get());
  ring.add(&second);
  REQUIRE(ring.focus(&second));

  int adds = 0, resets = 0;
  anchor->on_activate([&] { ++adds; });
  second.on_activate([&] { ++resets; });
  Screen screen{12, 3};
  auto frame = [&] {
    backdrop(screen);
    anchor->draw(screen);
    second.draw(screen);
    tip.set_focused(ring.current() == anchor.get());
    tip.draw(screen);
  };
  auto keyboard = [&](const Event& event) {
    CHECK_FALSE(tip.on_event(event));
    return ring.handle_key(event);
  };
  auto mouse = [&](const Event& event) {
    CHECK_FALSE(tip.on_event(event));
    const auto& m = std::get<MouseEvent>(event);
    if (m.action() == MouseAction::Press) ring.focus_at(m.x, m.y);
    return app.route(event, *anchor, second, tip);
  };

  frame();
  const auto reset_row = row_text(screen, 1);
  REQUIRE(keyboard(tfsupport::key(Key::Tab)));
  CHECK(ring.current() == anchor.get());
  frame();
  CHECK(row_text(screen, 1) == "[Add one]...");
  CHECK(keyboard(tfsupport::key(Key::Enter)));
  CHECK(adds == 1);
  CHECK_FALSE(keyboard(tfsupport::key(Key::Escape)));
  REQUIRE(keyboard(tfsupport::key(Key::Tab)));
  CHECK(ring.current() == &second);
  frame();
  CHECK(row_text(screen, 1) == reset_row);

  CHECK_FALSE(mouse(tfsupport::motion(0, 0)));
  tip.on_tick(500ms);
  frame();
  CHECK(row_text(screen, 1) == "[Add one]...");
  CHECK(ring.current() == &second);     // hover doesn't steal focus
  CHECK(mouse(tfsupport::press(0, 1))); // through visible help to Reset
  CHECK(resets == 1);
  frame();
  CHECK(row_text(screen, 1) == reset_row);
  CHECK(mouse(tfsupport::press(0, 0))); // anchor still clickable
  CHECK(adds == 2);
  CHECK(ring.current() == anchor.get());

  // An actual activation can remove the anchor. Observe first, route to
  // the button, and release the app's borrowed focus entries in its callback.
  // The surviving help owns its text; resetting it after deletion is safe.
  anchor->on_activate([&] {
    ring.clear();
    anchor.reset();
    tip.reset_transient();
    tip.set_focused(false);
    tip.set_geometry({});
  });
  CHECK(mouse(tfsupport::press(0, 0)));
  REQUIRE_FALSE(anchor);
  CHECK(ring.current() == nullptr);
  paint(tip, screen);
  check_unchanged(screen);
  CHECK(tip.text() == "Add one");
}

TEST_CASE("Tooltip brackets survive colorless fallback and repaint",
          "[tooltip][render]") {
  Screen screen{10, 3};
  Tooltip tip{"Help"};
  tip.set_geometry({1, 0, 2, 1});
  Theme palette;
  palette.glyphs = BorderStyle::Ascii;
  palette.surface_fg = {1, 2, 3};
  palette.surface_bg = {4, 5, 6};
  tip.set_theme(palette);
  tip.set_focused(true);
  paint(tip, screen);
  CHECK(screen.at(1, 1).fg == palette.surface_fg);
  CHECK(screen.at(1, 1).bg == palette.surface_bg);

  std::string wire;
  FallbackDriver driver;
  REQUIRE(driver.init());
  driver.set_output(&wire);
  Renderer renderer{driver};
  tfsupport::TerminalGrid terminal{10, 3};
  renderer.present(screen);
  renderer.flush();
  terminal.feed(wire);
  CHECK(terminal.row_text(0) == "..........");
  CHECK(terminal.row_text(1) == ".[Help]...");
  CHECK(terminal.row_text(2) == "..........");

  wire.clear();
  tip.set_focused(false);
  paint(tip, screen);
  renderer.present(screen);
  renderer.flush();
  terminal.feed(wire);
  CHECK(terminal.row_text(1) == "..........");
}
