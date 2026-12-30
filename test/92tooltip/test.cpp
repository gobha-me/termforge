#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <limits>
#include <optional>
#include <string>

#include "support/screen.hpp"
#include "termforge/core/app.hpp"
#include "termforge/core/renderer.hpp"
#include "termforge/drivers/fallback_driver.hpp"
#include "termforge/widgets/button.hpp"
#include "termforge/widgets/focus_ring.hpp"
#include "termforge/widgets/tooltip.hpp"

using namespace std::chrono_literals;
using namespace termforge;
using tfsupport::row_text;

namespace {

constexpr Tooltip::Clock::time_point kStart{};
constexpr auto kExpiry = Tooltip::kHoverDelay + Tooltip::kHoverDuration;

auto motion(int x, int y) -> MouseEvent {
  return {.x = x, .y = y, .button = 3, .motion = true};
}

auto show_keyboard(Tooltip& tip, Screen& screen, Rect anchor) -> void {
  tip.set_anchor(anchor);
  tip.set_anchor_focused(true);
  tip.draw(screen);
  tip.observe(KeyEvent{.key = Key::F1}, kStart);
  tip.draw(screen);
}

class HelpApp final : public App {
 public:
  using App::screen;

  HelpApp() {
    set_clock(&clock);
    set_frame_ms(0);
    focus.add(&*anchor);
    focus.add(&action);
    tip->set_anchor_focused(true);
    anchor->on_activate([this] { ++keys_to_anchor; });
    action.on_activate([this] {
      ++activations;
      focus.clear();
      anchor.reset();
      if (remove_tooltip) tip.reset();
    });
  }

  auto frame() -> void {
    std::string output;
    test_run_frames(1, 24, 6, &output);
  }

  auto replace_anchor() -> void {
    tip->reset_transient();
    focus.clear();
    anchor.emplace("New");
    focus.add(&*anchor);
    focus.add(&action);
    anchor_rect = {12, 2, 8, 1};
    tip->set_text("New help");
  }

  SyntheticClock clock;
  std::optional<Button> anchor{std::in_place, "Anchor"};
  Rect anchor_rect{2, 1, 8, 1};
  Button action{"Action"};
  std::optional<Tooltip> tip{std::in_place, "Help"};
  FocusRing focus;
  int keys_to_anchor{0};
  int activations{0};
  int escapes{0};
  int help_keys{0};
  bool remove_tooltip{false};

 protected:
  auto on_event(const Event& event) -> void override {
    if (tip) tip->observe(event, now_steady());
    if (const auto* mouse = std::get_if<MouseEvent>(&event)) {
      if (mouse->pressed) focus.focus_at(mouse->x, mouse->y);
      route_mouse(*mouse, {anchor ? &*anchor : nullptr, &action,
                           tip ? &*tip : nullptr});
    } else if (!focus.handle_key(event)) {
      if (const auto* key = std::get_if<KeyEvent>(&event)) {
        if (key->key == Key::Escape) ++escapes;
        if (key->key == Key::F1) ++help_keys;
      }
    }
    if (tip) tip->set_anchor_focused(anchor && focus.current() == &*anchor);
  }

  auto on_tick(std::chrono::duration<double>) -> void override {
    if (tip) tip->update(now_steady());
  }

  auto on_render(Screen& screen) -> void override {
    screen.clear();
    if (anchor) {
      anchor->set_geometry(anchor_rect);
      anchor->draw(screen);
    }
    action.set_geometry({2, 3, 8, 1});
    action.draw(screen);
    if (tip) {
      tip->set_anchor(anchor ? anchor->rect() : Rect{});
      tip->draw(screen);
    }
  }
};

} // namespace

TEST_CASE("Tooltip places help beside the clipped anchor", "[tooltip]") {
  Screen screen{12, 9};
  Tooltip tip{"Help"};
  tip.set_style(BorderStyle::Ascii);
  screen.write_text(0, 1, "Anchor", {}, {});
  show_keyboard(tip, screen, {-4, 1, 7, 1});
  REQUIRE(tip.rect() == Rect{0, 2, 6, 3});
  CHECK(row_text(screen, 1) == "Anchor      ");
  CHECK(row_text(screen, 2) == "+----+      ");
  CHECK(row_text(screen, 3) == "|Help|      ");

  screen.clear();
  screen.write_text(11, 8, "A", {}, {});
  tip.set_anchor({11, 8, 8, 8});
  tip.draw(screen);
  REQUIRE(tip.rect() == Rect{6, 5, 6, 3});
  CHECK(row_text(screen, 6) == "      |Help|");
  CHECK(screen.text_at(11, 8) == "A");

  constexpr int far = std::numeric_limits<int>::max();
  for (const Rect invisible :
       {Rect{far, 0, far, 2}, Rect{-far, 0, far, 2}, Rect{0, far, 2, far},
        Rect{0, 0, 0, 3}, Rect{0, 0, 2, -1}}) {
    CAPTURE(invisible.x, invisible.y, invisible.w, invisible.h);
    screen.clear();
    screen.write_text(0, 0, "stay", {}, {});
    show_keyboard(tip, screen, invisible);
    CHECK(tip.rect().empty());
    CHECK(row_text(screen, 0) == "stay        ");
    CHECK_FALSE(tip.dirty());
  }
}

TEST_CASE("Tooltip bounds help on zero, tiny and wide screens", "[tooltip]") {
  Tooltip tip{"Help"};
  Screen empty{0, 0};
  show_keyboard(tip, empty, {0, 0, 1, 1});
  CHECK(tip.rect().empty());

  Screen tiny{1, 2};
  tiny.write_text(0, 0, "A", {}, {});
  show_keyboard(tip, tiny, {0, 0, 1, 1});
  CHECK(tip.rect() == Rect{0, 1, 1, 1});
  CHECK(row_text(tiny, 0) == "A");
  CHECK(row_text(tiny, 1) == "H");
  tip.set_text("界");
  tiny.clear();
  tip.draw(tiny);
  CHECK(tip.rect().empty());
  CHECK(row_text(tiny, 1) == " ");

  Screen two{2, 2};
  show_keyboard(tip, two, {0, 1, 2, 1});
  CHECK(tip.rect() == Rect{0, 0, 2, 1});
  CHECK(row_text(two, 0) == "界");

  Screen one_row{12, 1};
  one_row.write_text(0, 0, "Anchor", {}, {});
  tip.set_text("Help");
  show_keyboard(tip, one_row, {0, 0, 6, 1});
  CHECK(tip.rect().empty());
  CHECK(row_text(one_row, 0) == "Anchor      ");

  Screen wide{100, 5};
  tip.set_text(std::string(100, 'x'));
  show_keyboard(tip, wide, {98, 0, 1, 1});
  CHECK(tip.rect() == Rect{52, 1, Tooltip::kMaxWidth, 3});
  CHECK(row_text(wide, 2, 53, Tooltip::kMaxWidth - 2) ==
        std::string(Tooltip::kMaxWidth - 2, 'x'));
}

TEST_CASE("Tooltip owns sanitized Unicode before measuring and drawing",
          "[tooltip]") {
  Tooltip tip;
  {
    const std::string source = "\033[31m界e\xCC\x81\xC2\x9B"
                               "2JZ\a";
    tip.set_text(source);
  }
  CHECK(tip.text() == "界e\xCC\x81Z");
  Screen screen{5, 4};
  show_keyboard(tip, screen, {0, 0, 1, 1});
  REQUIRE(tip.rect() == Rect{0, 1, 5, 3});
  CHECK(row_text(screen, 2) == "│界e\xCC\x81│");
  CHECK(screen.text_at(2, 2) == tfsupport::kContinuation);
  CHECK(screen.text_at(3, 2) == "e\xCC\x81");
  tip.set_text("\033[2J\xCC\x81");
  screen.clear();
  tip.draw(screen);
  CHECK(tip.rect().empty());
  CHECK(row_text(screen, 2) == "     ");
}

TEST_CASE("Tooltip is legible on the colorless driver", "[tooltip]") {
  Tooltip tip{"Help"};
  Theme theme;
  theme.glyphs = BorderStyle::Ascii;
  theme.surface_fg = {12, 34, 56};
  theme.surface_bg = {60, 70, 80};
  tip.set_theme(theme);
  Screen screen{10, 5};
  show_keyboard(tip, screen, {2, 0, 1, 1});
  CHECK(screen.at(3, 2).fg == theme.surface_fg);
  CHECK(screen.at(3, 2).bg == theme.surface_bg);
  CHECK(screen.at(2, 2).bg == theme.surface_bg);

  FallbackDriver driver;
  std::string bytes;
  driver.set_output(&bytes);
  Renderer renderer{driver};
  renderer.present(screen);
  renderer.flush();
  CHECK(bytes.find("+----+") != std::string::npos);
  CHECK(bytes.find("|Help|") != std::string::npos);
  CHECK(bytes.find('m') == std::string::npos);
}

TEST_CASE("Tooltip hover has one bounded window per entry", "[tooltip]") {
  Screen screen{20, 8};
  Tooltip tip{"Help"};
  tip.set_anchor({2, 1, 3, 1});
  tip.draw(screen);

  tip.observe(motion(2, 1), kStart);
  tip.observe(motion(3, 1), kStart + 250ms);
  tip.update(kStart + Tooltip::kHoverDelay - 1ms);
  CHECK_FALSE(tip.dirty());
  tip.draw(screen);
  CHECK(tip.rect().empty());
  tip.update(kStart + Tooltip::kHoverDelay);
  CHECK(tip.dirty());
  tip.draw(screen);
  REQUIRE_FALSE(tip.rect().empty());

  tip.update(kStart + kExpiry - 1ms);
  CHECK_FALSE(tip.dirty());
  tip.update(kStart + kExpiry);
  CHECK(tip.dirty());
  tip.draw(screen);
  CHECK(tip.rect().empty());
  tip.observe(motion(4, 1), kStart + 5s);
  tip.update(kStart + 6s);
  tip.draw(screen);
  CHECK(tip.rect().empty());

  tip.observe(motion(6, 1), kStart + 6s);
  tip.observe(motion(2, 1), kStart + 7s);
  tip.update(kStart + 8s);
  tip.draw(screen);
  REQUIRE_FALSE(tip.rect().empty());
  tip.observe(motion(tip.rect().x, tip.rect().y), kStart + 8s);
  tip.draw(screen);
  CHECK(tip.rect().empty());
}

TEST_CASE("Tooltip discards stale or interrupted hover", "[tooltip]") {
  Screen screen{20, 8};
  Tooltip tip{"Help"};
  tip.set_anchor({-2, 1, 5, 1});
  tip.draw(screen);
  tip.observe(motion(-1, 1), kStart);
  tip.update(kStart + Tooltip::kHoverDelay);
  tip.draw(screen);
  CHECK(tip.rect().empty());

  tip.observe(motion(1, 1), kStart + 1s);
  tip.update(kStart + 1s + kExpiry);
  tip.draw(screen);
  CHECK(tip.rect().empty());

  tip.observe(motion(5, 1), kStart + 6s);
  tip.observe(motion(1, 1), kStart + 7s);
  tip.observe(MouseEvent{.x = 1, .y = 1, .button = -1, .scroll_left = true},
              kStart + 7s + 250ms);
  tip.update(kStart + 8s);
  tip.draw(screen);
  CHECK(tip.rect().empty());

  tip.observe(motion(5, 1), kStart + 8s);
  tip.observe(motion(1, 1), kStart + 8s);
  tip.observe(ResizeEvent{18, 8}, kStart + 8s);
  tip.update(kStart + 9s);
  tip.draw(screen);
  CHECK(tip.rect().empty());

  tip.observe(motion(1, 1), kStart + 9s);
  tip.set_anchor({0, 1, 3, 1});
  tip.update(kStart + 10s);
  tip.draw(screen);
  CHECK(tip.rect().empty());
}

TEST_CASE("Tooltip hover clock comparisons handle extreme timestamps",
          "[tooltip]") {
  Screen screen{20, 8};
  Tooltip tip{"Help"};
  tip.set_anchor({2, 1, 3, 1});
  tip.draw(screen);

  tip.observe(motion(2, 1), Tooltip::Clock::time_point::min());
  tip.update(Tooltip::Clock::time_point::max());
  tip.draw(screen);
  CHECK(tip.rect().empty());

  tip.reset_transient();
  tip.observe(motion(2, 1),
              Tooltip::Clock::time_point::max() - Tooltip::kHoverDelay);
  tip.update(Tooltip::Clock::time_point::max());
  tip.draw(screen);
  CHECK_FALSE(tip.rect().empty());
}

TEST_CASE("Tooltip ignores direct focus and handles only plain F1 presses",
          "[tooltip]") {
  Screen screen{20, 8};
  Tooltip tip{"Help"};
  tip.set_anchor({2, 1, 3, 1});
  tip.draw(screen);
  tip.set_focused(true);
  CHECK_FALSE(tip.focused());
  CHECK_FALSE(tip.focusable());
  tip.observe(KeyEvent{.key = Key::F1}, kStart);
  tip.draw(screen);
  CHECK(tip.rect().empty());

  tip.set_anchor_focused(true);
  CHECK_FALSE(tip.on_event(KeyEvent{.key = Key::F1}));
  tip.observe(KeyEvent{.key = Key::F1, .action = KeyAction::Release}, kStart);
  tip.observe(KeyEvent{.key = Key::F1, .action = KeyAction::Repeat}, kStart);
  tip.observe(KeyEvent{.key = Key::F1, .shift = true}, kStart);
  tip.draw(screen);
  CHECK(tip.rect().empty());
}

TEST_CASE("Tooltip reflows keyboard help and resets for a replacement anchor",
          "[tooltip]") {
  Screen screen{20, 8};
  Tooltip tip{"Help"};
  show_keyboard(tip, screen, {8, 1, 3, 1});
  REQUIRE(tip.rect() == Rect{8, 2, 6, 3});

  tip.observe(ResizeEvent{10, 3}, kStart + 1s);
  Screen smaller{10, 3};
  tip.draw(smaller);
  CHECK(tip.rect() == Rect{6, 2, 4, 1});
  CHECK(row_text(smaller, 2) == "      Help");

  tip.reset_transient();
  CHECK(tip.dirty());
  smaller.clear();
  tip.draw(smaller);
  CHECK(tip.rect().empty());
  tip.reset_transient();
  CHECK_FALSE(tip.dirty());

  tip.observe(ResizeEvent{8, 3}, kStart + 2s);
  tip.observe(KeyEvent{.key = Key::F1}, kStart + 2s);
  Screen clipped{8, 3};
  tip.draw(clipped);
  CHECK(tip.rect().empty());

  tip.observe(ResizeEvent{10, 3}, kStart + 3s);
  tip.draw(smaller);
  CHECK(tip.rect().empty());
}

TEST_CASE("Tooltip keyboard help coexists with App focus and key routing",
          "[tooltip]") {
  HelpApp app;
  app.frame();
  app.post(KeyEvent{.key = Key::F1});
  app.frame();
  REQUIRE_FALSE(app.tip->rect().empty());
  CHECK(app.focus.current() == &*app.anchor);
  CHECK_FALSE(app.modal());

  app.clock.advance(10s);
  app.post(motion(20, 5));
  app.post(KeyEvent{.key = Key::Enter});
  app.frame();
  CHECK(app.keys_to_anchor == 1);
  CHECK_FALSE(app.tip->rect().empty());

  app.post(KeyEvent{.key = Key::Tab});
  app.post(KeyEvent{.key = Key::F1});
  app.frame();
  CHECK(app.tip->rect().empty());
  CHECK(app.focus.current() == &app.action);
  CHECK(row_text(app.screen(), 3, 2, 8) == " Action ");

  app.post(KeyEvent{.key = Key::Tab, .shift = true});
  app.post(KeyEvent{.key = Key::F1});
  app.frame();
  REQUIRE_FALSE(app.tip->rect().empty());
  app.post(KeyEvent{.key = Key::Escape});
  app.frame();
  CHECK(app.tip->rect().empty());
  CHECK(app.escapes == 1);
}

TEST_CASE("Tooltip opens on F1 in the same App frame as a resize",
          "[tooltip]") {
  HelpApp app;
  app.frame();
  REQUIRE(app.tip->rect().empty());
  REQUIRE(app.focus.current() == &*app.anchor);

  REQUIRE(app.set_size({26, 7}).has_value());
  app.post(KeyEvent{.key = Key::F1});
  app.frame();

  CHECK(app.screen().cols() == 26);
  CHECK(app.screen().rows() == 7);
  CHECK(app.help_keys == 1);
  CHECK(app.focus.current() == &*app.anchor);
  CHECK_FALSE(app.modal());
  CHECK(app.tip->rect() == Rect{2, 2, 6, 3});
  CHECK(row_text(app.screen(), 3, 3, 4) == "Help");
}

TEST_CASE("Tooltip requires a fresh F1 after App replaces the focused anchor",
          "[tooltip]") {
  HelpApp app;
  app.anchor->on_activate([&app] { app.replace_anchor(); });
  app.frame();
  app.post(KeyEvent{.key = Key::F1});
  app.frame();
  REQUIRE(app.tip->rect() == Rect{2, 2, 6, 3});
  CHECK(row_text(app.screen(), 3, 3, 4) == "Help");
  CHECK(app.help_keys == 1);

  app.anchor_rect = {4, 1, 8, 1};
  app.frame();
  REQUIRE(app.tip->rect() == Rect{4, 2, 6, 3});
  CHECK(row_text(app.screen(), 3, 5, 4) == "Help");

  app.post(KeyEvent{.key = Key::Enter});
  app.frame();
  REQUIRE(app.anchor);
  CHECK(app.anchor->rect() == Rect{12, 2, 8, 1});
  CHECK(app.focus.current() == &*app.anchor);
  CHECK(row_text(app.screen(), 2, 14, 3) == "New");
  CHECK(app.tip->rect().empty());
  CHECK(row_text(app.screen(), 4, 13, 8) == "        ");
  CHECK(app.help_keys == 1);

  app.post(KeyEvent{.key = Key::F1});
  app.frame();
  CHECK(app.help_keys == 2);
  CHECK(app.focus.current() == &*app.anchor);
  CHECK(app.tip->rect() == Rect{12, 3, 10, 3});
  CHECK(row_text(app.screen(), 4, 13, 8) == "New help");
}

TEST_CASE("Tooltip mouse events reach controls beneath its cells",
          "[tooltip]") {
  HelpApp app;
  app.remove_tooltip = GENERATE(false, true);
  app.frame();
  app.post(motion(2, 1));
  app.frame();
  CHECK(app.tip->rect().empty());
  app.clock.advance(Tooltip::kHoverDelay);
  app.frame();
  REQUIRE(app.tip->rect() == Rect{2, 2, 6, 3});
  REQUIRE(app.screen().text_at(3, 3) == "H");
  CHECK_FALSE(app.tip->hit_test_tree(3, 3));
  CHECK_FALSE(app.modal());

  app.post(MouseEvent{.x = 3, .y = 3, .pressed = true});
  app.frame();
  CHECK(app.activations == 1);
  CHECK_FALSE(app.anchor);
  CHECK(app.focus.current() == nullptr);
  if (app.remove_tooltip)
    CHECK_FALSE(app.tip);
  else
    CHECK(app.tip->rect().empty());
  CHECK(row_text(app.screen(), 3, 2, 8) == " Action ");
}
