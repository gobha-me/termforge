#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "support/apc.hpp"
#include "support/terminal_grid.hpp"
#include "termforge/core/app.hpp"
#include "termforge/core/byte_sink.hpp"
#include "termforge/core/image_transport.hpp"
#include "termforge/drivers/kitty_driver.hpp"
#include "termforge/widgets/dialog.hpp"
#include "termforge/widgets/focus_ring.hpp"
#include "termforge/widgets/notebook.hpp"
#include "termforge/widgets/pixel_surface.hpp"
#include "termforge/widgets/scroll_view.hpp"

using namespace termforge;

namespace {

constexpr Rgb kFg{23, 45, 67};
constexpr Rgb kBg{89, 98, 76};
constexpr std::string_view kSpill = "A\u0301\u0302";
constexpr std::string_view kContinuation{"\0", 1};

class Probe final : public Widget {
 public:
  std::function<void(Screen&, Rect)> paint;
  bool accept{true}, tabbable{true}, allow_hit{true};
  bool escape_hit{false}, take_tab{false}, decline_wheel{false};
  int draws{0}, events{0}, ticks{0}, resets{0}, focus_calls{0};
  Rect last_geometry;
  MouseEvent pointer;
  std::string paste;

  auto draw(Screen& screen) -> void override {
    ++draws;
    last_geometry = rect();
    if (paint) paint(screen, rect());
  }

  auto on_event(const Event& event) -> bool override {
    ++events;
    if (const auto* mouse = std::get_if<MouseEvent>(&event)) {
      pointer = *mouse;
      if (decline_wheel && mouse->action() == MouseAction::Wheel) return false;
    }
    if (const auto* text = std::get_if<PasteEvent>(&event)) paste = text->text;
    if (const auto* key = std::get_if<KeyEvent>(&event))
      return key->key == Key::Tab && take_tab;
    return accept;
  }

  auto on_tick(std::chrono::duration<double>) -> void override { ++ticks; }
  auto reset_transient() -> void override { ++resets; }
  auto focusable() const -> bool override { return tabbable; }
  auto set_focused(bool focus) -> void override {
    ++focus_calls;
    Widget::set_focused(focus);
  }
  auto hit_test_tree(int x, int y) const -> bool override {
    return allow_hit && (escape_hit || Widget::hit_test_tree(x, y));
  }
};

auto one(ScrollView& view, Widget& child, Rect bounds) {
  return view.set_items(std::array{ScrollViewItem{&child, bounds}});
}

auto pointer(int x, int y, MouseAction action) -> MouseEvent {
  return {.x = x,
          .y = y,
          .pressed = action == MouseAction::Press,
          .motion = action == MouseAction::Drag};
}

auto tab(bool reverse = false, KeyAction action = KeyAction::Press)
    -> KeyEvent {
  return {.key = Key::Tab, .shift = reverse, .action = action};
}

} // namespace

static_assert(!std::is_copy_constructible_v<ScrollView>);
static_assert(!std::is_move_constructible_v<ScrollView>);

TEST_CASE("ScrollView confines whole-grid and mutable cell writes to each slot",
          "[scrollview][failure]") {
  Screen screen{9, 4};
  const auto seed = [&] {
    for (int y = 0; y < screen.rows(); ++y)
      screen.write_text(0, y, "sssssssss", kFg, kBg);
  };
  seed();

  Probe hostile, sibling;
  Cell* retained_cell = nullptr;
  hostile.paint = [&](Screen& target, Rect r) {
    CHECK(&target != &screen);
    CHECK(target.cols() == 3);
    CHECK(target.rows() == 2);
    target.clear(kBg, kFg, Attr::Bold);
    target.write_text(r.x, r.y, kSpill, kFg, kBg, Attr::Underline);
    Cell& held = target.at(1, 0);
    held.fg = kFg;
    retained_cell = &held;
    target.at(3, 0) = held;
    target.fill_rect(3, 0, 20, 20, kBg, kBg);
  };
  sibling.paint = [&](Screen& target, Rect r) {
    REQUIRE(retained_cell);
    CHECK(&target.at(1, 0) != retained_cell);
    retained_cell->fg = kBg;
    target.write_text(r.x, r.y, "XY", kFg, kBg);
  };

  ScrollView view;
  view.set_geometry({1, 1, 6, 2});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&hostile, {0, 0, 3, 2}},
                                    ScrollViewItem{&sibling, {3, 0, 2, 2}}}));
  view.draw(screen);
  CHECK(screen.text_at(0, 1) == "s");
  CHECK(screen.text_at(7, 1) == "s");
  CHECK(screen.text_at(1, 0) == "s");
  CHECK(screen.text_at(1, 3) == "s");
  CHECK(screen.text_at(1, 1) == kSpill);
  CHECK(screen.at(1, 1).attrs == Attr::Underline);
  CHECK(screen.at(1, 1).bg == kBg);
  CHECK(screen.at(2, 1).fg == kFg);
  CHECK(screen.at(2, 1).attrs == Attr::Bold);
  CHECK(screen.text_at(4, 1) == "X");
  CHECK(screen.text_at(5, 1) == "Y");
  CHECK(screen.text_at(6, 1).empty());
}

TEST_CASE("ScrollView discards malformed scratch and leaves siblings intact",
          "[scrollview][failure]") {
  Screen screen{7, 3};
  screen.write_text(0, 1, "!.....!", kFg, kBg);
  Probe attacker, sibling;
  sibling.paint = [](Screen& target, Rect r) {
    target.write_text(r.x, r.y, "ok", kFg, kBg);
  };
  ScrollView view;
  view.set_geometry({1, 1, 5, 1});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&attacker, {0, 0, 2, 1}},
                                    ScrollViewItem{&sibling, {2, 0, 2, 1}}}));
  SECTION("different dimensions") {
    attacker.paint = [](Screen& target, Rect) {
      target.resize(4, 2);
      target.write_text(0, 0, "xxxx", kFg, kBg);
    };
  }
  SECTION("moved-from backing with original dimensions") {
    attacker.paint = [](Screen& target, Rect) {
      auto stolen = std::move(target);
      CHECK(stolen.cols() == 2);
    };
  }
  view.draw(screen);
  CHECK(screen.text_at(0, 1) == "!");
  CHECK(screen.text_at(1, 1).empty());
  CHECK(screen.text_at(2, 1).empty());
  CHECK(screen.text_at(3, 1) == "o");
  CHECK(screen.text_at(4, 1) == "k");
  CHECK(screen.text_at(6, 1) == "!");
}

TEST_CASE("ScrollView repairs wide halves made by raw cell copies",
          "[scrollview][failure]") {
  Screen screen{8, 3};
  screen.write_text(0, 1, "s......s", kFg, kBg);
  Probe child;
  child.paint = [](Screen& target, Rect) {
    // A hostile replacement returns valid dimensions and backing. It can
    // also bypass write_text's edge repair with raw mutable Cell copies.
    Screen replacement{target.cols(), target.rows()};
    REQUIRE(replacement.cols() == 6);
    replacement.write_text(1, 0, "界", kFg, kBg, Attr::Bold);
    replacement.at(0, 0) = replacement.at(2, 0);
    replacement.at(5, 0) = replacement.at(1, 0);
    replacement.at(3, 0) = replacement.at(1, 0);
    replacement.write_text(4, 0, "Q", kBg, kFg);
    target = std::move(replacement);
  };
  ScrollView view;
  view.set_geometry({1, 1, 6, 1});
  REQUIRE(one(view, child, {0, 0, 6, 1}));
  view.draw(screen);

  CHECK(screen.text_at(0, 1) == "s");
  CHECK(screen.text_at(1, 1) == " ");
  CHECK(screen.text_at(2, 1) == "界");
  CHECK(screen.text_at(3, 1) == kContinuation);
  CHECK(screen.text_at(4, 1) == " ");
  CHECK(screen.text_at(5, 1) == "Q");
  CHECK(screen.text_at(6, 1) == " ");
  CHECK(screen.text_at(6, 1) != "界");
  CHECK(screen.at(1, 1).attrs == Attr::Bold);
  CHECK(screen.at(6, 1).bg == kBg);
  CHECK(screen.text_at(7, 1) == "s");
}

TEST_CASE("ScrollView translates and clips without changing full child size",
          "[scrollview]") {
  Screen screen{5, 3};
  screen.write_text(0, 2, "-----", kFg, kBg);
  Probe child;
  child.paint = [](Screen& target, Rect r) {
    CHECK(r == Rect{-1, -2, 5, 4});
    CHECK(target.cols() == 3);
    CHECK(target.rows() == 2);
    target.write_text(r.x, r.y + 2, "界ab界", kFg, kBg);
    target.write_text(r.x, r.y + 3, "0" + std::string(kSpill), kFg, kBg);
  };
  ScrollView view;
  view.set_geometry({-1, 0, 5, 2});
  REQUIRE(one(view, child, {0, 0, 5, 4}));
  REQUIRE(view.set_offset(2));
  view.draw(screen);
  CHECK(view.viewport_rect() == Rect{0, 0, 3, 2});
  CHECK(screen.text_at(0, 0) == " ");
  CHECK(screen.text_at(1, 0) == "a");
  CHECK(screen.text_at(2, 0) == "b");
  CHECK_FALSE(screen.text_at(3, 0).empty()); // bar
  CHECK(screen.text_at(0, 1) == kSpill);
  CHECK(screen.text_at(0, 2) == "-");
  CHECK(screen.text_at(4, 0).empty());
}

TEST_CASE(
    "ScrollView registration validates atomically and borrows descriptors",
    "[scrollview][failure]") {
  constexpr int hi = std::numeric_limits<int>::max();
  Screen screen{4, 2};
  Probe retained, other;
  ScrollView view;
  view.set_geometry({0, 0, 4, 2});
  std::array slots{ScrollViewItem{&retained, {0, 0, 2, 2}}};
  REQUIRE(view.set_items(slots));
  slots[0] = {&other, {2, 0, 2, 2}};
  view.draw(screen);
  view.set_focused(true);
  REQUIRE(retained.focused());
  REQUIRE(view.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(view.capturing());

  for (const auto invalid : {ScrollViewItem{nullptr, {2, 0, 1, 1}},
                             ScrollViewItem{&view, {2, 0, 1, 1}},
                             ScrollViewItem{&retained, {2, 0, 1, 1}},
                             ScrollViewItem{&other, {1, 0, 1, 1}},
                             ScrollViewItem{&other, {-1, 0, 2, 1}},
                             ScrollViewItem{&other, {2, -1, 1, 1}},
                             ScrollViewItem{&other, {2, 0, 0, 1}},
                             ScrollViewItem{&other, {2, 0, 1, -1}},
                             ScrollViewItem{&other, {hi, 0, 1, 1}},
                             ScrollViewItem{&other, {0, hi, 1, 1}}}) {
    const auto result = view.set_items(
        std::array{ScrollViewItem{&retained, {0, 0, 2, 2}}, invalid});
    REQUIRE_FALSE(result);
    CHECK(result.error().severity == Severity::Warning);
    CHECK(view.capturing());
    CHECK(retained.focused());
    CHECK(view.hit_test(0, 0));
  }
  const auto offset_error = view.set_offset(-1);
  REQUIRE_FALSE(offset_error);
  CHECK(offset_error.error().severity == Severity::Warning);
  CHECK(view.capturing());

  REQUIRE(view.set_items({}));
  CHECK_FALSE(view.capturing());
  CHECK_FALSE(retained.focused());
  CHECK(retained.resets == 1);
  CHECK(retained.rect().empty());
  CHECK_FALSE(view.hit_test(0, 0));
  CHECK_FALSE(view.on_event(pointer(0, 0, MouseAction::Release)));
  view.on_tick(std::chrono::milliseconds(1));
  view.draw(screen);
  CHECK(retained.draws == 1);
  CHECK(retained.ticks == 0);
  CHECK(other.draws == 0);
}

TEST_CASE("ScrollView handles empty tiny collapsed and extreme geometry",
          "[scrollview][failure]") {
  constexpr int lo = std::numeric_limits<int>::min();
  constexpr int hi = std::numeric_limits<int>::max();
  Screen empty{0, 3};
  Screen screen{2, 2};
  Probe child, offscreen;
  child.paint = [](Screen& target, Rect r) {
    target.write_text(0, 0, "v", kFg, kBg);
    CHECK(r.w == 1);
    CHECK(r.h == hi);
    CHECK(target.cols() == 1);
  };
  ScrollView view;
  REQUIRE(view.set_items(
      std::array{ScrollViewItem{&child, {0, 0, 1, hi}},
                 ScrollViewItem{&offscreen, {hi - 1, 0, 1, hi}}}));
  view.set_geometry({0, 0, 1, 1});
  REQUIRE(view.set_offset(hi));
  view.draw(screen);
  CHECK(view.offset() == hi - 1);
  CHECK(view.viewport_rect() == Rect{0, 0, 1, 1});
  CHECK(screen.text_at(0, 0) == "v");
  CHECK(screen.text_at(1, 0).empty());
  REQUIRE(view.hit_test(0, 0));

  view.draw(empty);
  CHECK(view.offset() == hi - 1);
  CHECK(view.viewport_rect().empty());
  CHECK_FALSE(view.hit_test(0, 0));
  view.set_geometry({lo, lo, hi, hi});
  view.draw(screen);
  view.set_geometry({hi, hi, hi, hi});
  view.draw(screen);
  view.set_geometry({0, 0, 2, 0});
  view.draw(screen);
  view.on_tick(std::chrono::milliseconds(1));
  CHECK(child.draws == 1);
  CHECK(child.resets == 1);
  CHECK(child.ticks == 0);
  CHECK(offscreen.draws == 0);
  CHECK(offscreen.ticks == 0);
  CHECK(offscreen.events == 0);

  view.set_geometry({0, 0, 1, 2});
  view.draw(screen);
  CHECK(view.offset() == hi - 2);
  CHECK(view.viewport_rect() == Rect{0, 0, 1, 2});
  CHECK(child.draws == 2);
}

TEST_CASE("ScrollView projects extreme slots into screen-sized scratch",
          "[scrollview][failure]") {
  constexpr int hi = std::numeric_limits<int>::max();
  Screen screen{2, 2};
  Probe child;
  child.paint = [](Screen& target, Rect) {
    CHECK(target.cols() <= 2);
    CHECK(target.rows() == 2);
    target.write_text(0, 0, "x", kFg, kBg);
  };
  ScrollView view;
  view.set_geometry({0, 0, hi, hi - 1});
  REQUIRE(one(view, child, {0, 0, hi, hi}));
  REQUIRE(view.set_offset(hi));
  view.draw(screen);
  CHECK(view.offset() == 1);
  CHECK(view.viewport_rect() == Rect{0, 0, 2, 2});
  CHECK(child.last_geometry == Rect{0, -1, hi, hi});
  CHECK(screen.text_at(0, 0) == "x");
  CHECK(screen.text_at(1, 0).empty());

  view.set_geometry({1 - hi, 0, hi, 2});
  REQUIRE(view.set_offset(hi));
  view.draw(screen);
  CHECK(view.offset() == hi - 2);
  CHECK(view.viewport_rect() == Rect{0, 0, 1, 2});
  CHECK(child.last_geometry == Rect{1 - hi, 2 - hi, hi, hi});
  CHECK(screen.text_at(0, 0) == "x");
}

TEST_CASE("ScrollView focus and wheel use only the drawn layout",
          "[scrollview]") {
  Screen screen{5, 4};
  Probe first, second, hidden;
  ScrollView view;
  view.set_geometry({1, 0, 4, 3});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&first, {0, 0, 2, 1}},
                                    ScrollViewItem{&second, {0, 1, 2, 2}},
                                    ScrollViewItem{&hidden, {0, 5, 2, 2}}}));
  view.draw(screen);
  REQUIRE(view.focusable());
  view.set_focused(true);
  CHECK_FALSE(first.focused()); // bar is first
  CHECK_FALSE(view.on_event(tab(true)));
  CHECK_FALSE(view.on_event(tab(false, KeyAction::Release)));
  CHECK(view.on_event(tab()));
  CHECK(first.focused());
  CHECK(view.on_event(PasteEvent{"a"}));
  CHECK(first.paste == "a");
  first.take_tab = true;
  CHECK(view.on_event(tab()));
  CHECK(first.focused());
  first.take_tab = false;
  CHECK(view.on_event(tab()));
  CHECK(second.focused());
  CHECK_FALSE(view.on_event(tab()));
  CHECK(view.on_event(tab(true)));
  CHECK(first.focused());
  CHECK(view.on_event(tab(true)));
  CHECK_FALSE(first.focused());
  CHECK_FALSE(view.on_event(tab(true)));
  CHECK_FALSE(view.on_event(
      MouseEvent{.x = 1, .y = 0, .button = -1, .scroll_right = true}));
  CHECK(view.offset() == 0);

  first.accept = false;
  const int events_before_wheel = first.events;
  REQUIRE(view.on_event(
      MouseEvent{.x = 1, .y = 0, .button = -1, .scroll_down = true}));
  CHECK(first.events == events_before_wheel + 1);
  CHECK(view.offset() == 3);
  CHECK_FALSE(view.hit_test(1, 0)); // old clip invalidated until draw
  CHECK_FALSE(view.on_event(pointer(1, 0, MouseAction::Press)));
  view.on_tick(std::chrono::milliseconds(1));
  CHECK(first.ticks == 0);
  CHECK(hidden.draws == 0);
  CHECK(hidden.events == 0);
  view.draw(screen);
  CHECK(first.resets == 1);
  CHECK(second.resets == 1);
  CHECK(hidden.draws == 1);
  CHECK(view.on_event(KeyEvent{.key = Key::End})); // existing bar behavior
  CHECK(view.offset() == 4);
}

TEST_CASE("ScrollView capture never retargets and stale geometry stays inert",
          "[scrollview][failure]") {
  Screen screen{8, 5};
  Probe first, second;
  first.escape_hit = true; // a child cannot expand a hit outside its clip
  ScrollView view;
  view.set_geometry({2, 1, 5, 3});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&first, {0, 0, 2, 3}},
                                    ScrollViewItem{&second, {2, 0, 2, 3}}}));
  view.draw(screen);
  view.set_focused(true);
  CHECK_FALSE(view.hit_test_tree(1, 1));
  CHECK_FALSE(view.hit_test_tree(6, 1));
  second.allow_hit = false;
  CHECK_FALSE(view.hit_test_tree(4, 2));
  CHECK_FALSE(view.on_event(pointer(4, 2, MouseAction::Press)));
  CHECK(second.events == 0);
  second.allow_hit = true;
  REQUIRE(view.hit_test_tree(4, 2));
  REQUIRE(view.on_event(MouseEvent{.x = 3,
                                   .y = 2,
                                   .pressed = true,
                                   .ctrl = true,
                                   .alt = true,
                                   .shift = true}));
  REQUIRE(view.capturing());
  CHECK(first.pointer.x == 1);
  CHECK(first.pointer.y == 1);
  CHECK(first.pointer.ctrl);
  CHECK(first.pointer.alt);
  CHECK(first.pointer.shift);
  REQUIRE(view.on_event(pointer(4, 2, MouseAction::Drag)));
  CHECK_FALSE(view.capturing());
  CHECK(first.resets == 1);
  CHECK(second.events == 0);
  CHECK_FALSE(view.on_event(pointer(4, 2, MouseAction::Release)));
  CHECK(second.events == 0);

  REQUIRE(view.on_event(pointer(4, 2, MouseAction::Press)));
  REQUIRE(view.capturing());
  REQUIRE(view.on_event(pointer(5, 2, MouseAction::Release)));
  CHECK(second.pointer.x == 1);
  CHECK(second.pointer.y == 1);
  CHECK_FALSE(view.capturing());

  REQUIRE(view.on_event(pointer(2, 1, MouseAction::Press)));
  REQUIRE(view.capturing());
  Widget& inherited = view;
  inherited.set_geometry({3, 2, 5, 3});
  CHECK_FALSE(view.hit_test(2, 1));
  CHECK_FALSE(view.hit_test(3, 2));
  CHECK_FALSE(view.capturing());
  CHECK(view.on_event(pointer(4, 2, MouseAction::Drag)));
  CHECK(first.resets == 2);
  view.draw(screen);
  CHECK(view.hit_test(3, 2));

  REQUIRE(view.on_event(pointer(3, 2, MouseAction::Press)));
  REQUIRE(view.on_event(KeyEvent{.key = Key::Escape}));
  CHECK_FALSE(view.capturing());
  REQUIRE(view.on_event(pointer(3, 2, MouseAction::Press)));
  view.set_focused(false);
  CHECK_FALSE(view.capturing());
  REQUIRE(view.on_event(pointer(3, 2, MouseAction::Press)));
  CHECK_FALSE(view.on_event(ResizeEvent{8, 5}));
  CHECK_FALSE(view.capturing());
  CHECK_FALSE(view.hit_test(3, 2));
}

TEST_CASE("Nested ScrollViews compose scratch coordinates and visibility",
          "[scrollview]") {
  Screen screen{7, 4};
  screen.write_text(0, 0, "sssssss", kFg, kBg);
  Probe leaf, hidden;
  leaf.paint = [](Screen& target, Rect r) {
    target.write_text(r.x, r.y + 1, "abc", kFg, kBg);
  };
  ScrollView inner, outer;
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&leaf, {0, 0, 3, 2}},
                                     ScrollViewItem{&hidden, {0, 2, 3, 1}}}));
  outer.set_geometry({2, 0, 5, 2});
  REQUIRE(one(outer, inner, {0, 0, 4, 4}));
  REQUIRE(outer.set_offset(1));
  outer.draw(screen);
  CHECK(screen.text_at(1, 0) == "s");
  CHECK(screen.text_at(2, 0) == "a");
  REQUIRE(outer.on_event(pointer(3, 0, MouseAction::Press)));
  CHECK(leaf.pointer.x == 1);
  CHECK(leaf.pointer.y == 0);
  CHECK(outer.capturing());
  CHECK(inner.capturing());
  REQUIRE(outer.set_offset(2));
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(inner.capturing());
  CHECK(hidden.resets == 0);
  CHECK_FALSE(outer.hit_test(3, 0));
  outer.draw(screen);
  CHECK(leaf.resets >= 1);
  CHECK(hidden.draws == 2);
  CHECK_FALSE(outer.on_event(pointer(3, 0, MouseAction::Release)));
}

TEST_CASE("An outer FocusRing traverses ScrollView as one entry",
          "[scrollview]") {
  Probe previous, first, skipped, last, next;
  skipped.tabbable = false;
  Screen screen{5, 2};
  ScrollView view;
  view.set_geometry({0, 0, 4, 2});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 2}},
                                    ScrollViewItem{&skipped, {1, 0, 1, 2}},
                                    ScrollViewItem{&last, {2, 0, 1, 2}}}));
  view.draw(screen);

  FocusRing ring;
  ring.add(&previous);
  ring.add(&view);
  ring.add(&next);
  REQUIRE(ring.current() == &previous);
  REQUIRE(ring.handle_key(tab()));
  REQUIRE(ring.current() == &view);
  CHECK(first.focused());
  REQUIRE(ring.handle_key(tab()));
  CHECK(ring.current() == &view);
  CHECK_FALSE(skipped.focused());
  CHECK(last.focused());
  REQUIRE(ring.handle_key(tab()));
  REQUIRE(ring.current() == &next);
  CHECK_FALSE(last.focused());
  REQUIRE(ring.handle_key(tab(true)));
  REQUIRE(ring.current() == &view);
  CHECK(last.focused());
  REQUIRE(ring.handle_key(tab(true)));
  CHECK(first.focused());
  REQUIRE(ring.handle_key(tab(true)));
  CHECK(ring.current() == &previous);
}

TEST_CASE("ScrollView drops capture when the physical clip changes",
          "[scrollview][failure]") {
  Probe child;
  Screen full{5, 3}, short_screen{4, 1};
  ScrollView view;
  view.set_geometry({1, 0, 4, 3});
  REQUIRE(one(view, child, {0, 0, 4, 3}));
  view.draw(full);

  child.accept = false;
  CHECK_FALSE(view.on_event(pointer(4, 2, MouseAction::Press)));
  CHECK_FALSE(view.capturing());
  child.accept = true;
  REQUIRE(view.on_event(pointer(4, 2, MouseAction::Press)));
  REQUIRE(view.capturing());
  view.draw(short_screen);
  CHECK_FALSE(view.capturing());
  CHECK(child.resets == 1);
  CHECK_FALSE(view.hit_test(4, 2));
  CHECK_FALSE(view.on_event(pointer(2, 0, MouseAction::Release)));
  CHECK(child.events == 2);

  REQUIRE(view.on_event(pointer(2, 0, MouseAction::Press)));
  REQUIRE(view.capturing());
  view.reset_transient();
  CHECK_FALSE(view.capturing());
  CHECK(child.resets == 2);
  CHECK(view.hit_test(2, 0));
}

TEST_CASE("ScrollView cannot revive an observed stale layout",
          "[scrollview][review-geometry]") {
  Probe child;
  Screen screen{6, 2};
  ScrollView view;
  const Rect drawn{0, 0, 3, 2};
  view.set_geometry(drawn);
  REQUIRE(one(view, child, {0, 0, 3, 2}));
  view.draw(screen);
  REQUIRE(view.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(view.capturing());
  REQUIRE(view.hit_test(1, 0));

  Widget& inherited = view;
  inherited.set_geometry({2, 0, 3, 2});
  CHECK_FALSE(view.capturing());
  CHECK_FALSE(view.hit_test(1, 0));
  inherited.set_geometry(drawn);

  CHECK_FALSE(view.capturing());
  CHECK_FALSE(view.hit_test(1, 0));
  CHECK(view.viewport_rect().empty());
  CHECK(view.on_event(pointer(1, 0, MouseAction::Drag)));
  CHECK(child.events == 1);
  CHECK(child.resets == 1);
  view.draw(screen);
  REQUIRE(view.hit_test(1, 0));
  CHECK_FALSE(view.capturing());
  CHECK_FALSE(view.on_event(pointer(1, 0, MouseAction::Release)));
  CHECK(child.events == 1);
}

TEST_CASE("FocusRing re-enters ScrollView at the directional boundary",
          "[scrollview][review-direction]") {
  Probe previous, first, last, next;
  Screen screen{2, 1};
  ScrollView view;
  view.set_geometry({0, 0, 2, 1});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                    ScrollViewItem{&last, {1, 0, 1, 1}}}));
  view.draw(screen);
  FocusRing ring;
  ring.add(&previous);
  ring.add(&view);
  ring.add(&next);

  SECTION("Forward wraparound starts at the first child on every visit") {
    for (int loop = 1; loop <= 3; ++loop) {
      CAPTURE(loop);
      REQUIRE(ring.current() == &previous);
      REQUIRE(ring.handle_key(tab()));
      REQUIRE(ring.current() == &view);
      REQUIRE(first.focused());
      REQUIRE(ring.handle_key(tab()));
      REQUIRE(last.focused());
      REQUIRE(ring.handle_key(tab()));
      REQUIRE(ring.current() == &next);
      REQUIRE(ring.handle_key(tab()));
    }
  }

  SECTION("Reverse wraparound starts at the last child on every visit") {
    // Establish the working reverse re-entry after a forward exit.
    REQUIRE(ring.handle_key(tab()));
    REQUIRE(ring.handle_key(tab()));
    REQUIRE(ring.handle_key(tab()));
    for (int loop = 1; loop <= 3; ++loop) {
      CAPTURE(loop);
      REQUIRE(ring.current() == &next);
      REQUIRE(ring.handle_key(tab(true)));
      REQUIRE(ring.current() == &view);
      REQUIRE(last.focused());
      REQUIRE(ring.handle_key(tab(true)));
      REQUIRE(first.focused());
      REQUIRE(ring.handle_key(tab(true)));
      REQUIRE(ring.current() == &previous);
      REQUIRE(ring.handle_key(tab(true)));
    }
  }
}

TEST_CASE("ScrollView repairs focus in order after nested layout",
          "[scrollview][review-nested-focus]") {
  Probe first, leaf, last;
  Screen screen{1, 2};
  ScrollView inner, outer;
  REQUIRE(one(inner, leaf, {0, 0, 1, 1}));
  outer.set_geometry({0, 0, 1, 2});
  REQUIRE(outer.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 2}},
                                     ScrollViewItem{&inner, {0, 2, 1, 1}},
                                     ScrollViewItem{&last, {0, 3, 1, 1}}}));
  outer.draw(screen);
  outer.set_focused(true);
  REQUIRE(first.focused());
  REQUIRE(leaf.draws == 0);

  REQUIRE(outer.set_offset(2));
  outer.draw(screen);
  CHECK_FALSE(first.focused());
  REQUIRE(leaf.draws == 1);
  REQUIRE(inner.focusable());
  CHECK(inner.focused());
  CHECK(leaf.focused());
  CHECK_FALSE(last.focused());
  CHECK(outer.on_event(PasteEvent{"nested"}));
  CHECK(leaf.paste == "nested");

  outer.draw(screen);
  CHECK(leaf.focused());
  CHECK(outer.on_event(tab()));
  CHECK(last.focused());
}

TEST_CASE("Nested ScrollView scrolling cancels capture up the tree",
          "[scrollview][review-nested-capture]") {
  Probe leaf;
  Screen screen{5, 2};
  ScrollView inner, outer;
  REQUIRE(one(inner, leaf, {0, 0, 4, 5}));
  outer.set_geometry({0, 0, 5, 2});
  REQUIRE(one(outer, inner, {0, 0, 5, 2}));
  outer.draw(screen);
  outer.set_focused(true);
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(outer.capturing());
  REQUIRE(inner.capturing());

  leaf.decline_wheel = true;
  REQUIRE(outer.on_event(
      MouseEvent{.x = 1, .y = 0, .button = -1, .scroll_down = true}));
  CHECK(inner.offset() == 3);
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(outer.capturing());
  CHECK(leaf.resets == 1);
  CHECK_FALSE(outer.on_event(KeyEvent{.key = Key::Escape}));
  CHECK_FALSE(outer.on_event(pointer(1, 0, MouseAction::Drag)));
  CHECK(leaf.events == 2); // Initial press and the declined wheel.

  outer.draw(screen);
  REQUIRE(outer.hit_test(1, 0));
  CHECK_FALSE(outer.on_event(pointer(1, 0, MouseAction::Release)));
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Press)));
  CHECK(leaf.last_geometry == Rect{0, -3, 4, 5});
  CHECK(leaf.pointer.x == 1);
  CHECK(leaf.pointer.y == 0);
  REQUIRE(outer.capturing());
  REQUIRE(inner.capturing());
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Release)));
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(inner.capturing());
}

TEST_CASE("ScrollView preserves reverse re-entry and mouse-selected paste",
          "[scrollview]") {
  Probe previous, first, last, next;
  Screen screen{2, 1};
  ScrollView view;
  view.set_geometry({0, 0, 2, 1});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                    ScrollViewItem{&last, {1, 0, 1, 1}}}));
  view.draw(screen);
  FocusRing ring;
  ring.add(&previous);
  ring.add(&view);
  ring.add(&next);

  for (int loop = 1; loop <= 3; ++loop) {
    CAPTURE(loop);
    REQUIRE(ring.current() == &previous);
    REQUIRE(ring.handle_key(tab()));
    REQUIRE(first.focused());
    REQUIRE(ring.handle_key(tab()));
    REQUIRE(last.focused());
    REQUIRE(ring.handle_key(tab()));
    REQUIRE(ring.current() == &next);

    REQUIRE(ring.handle_key(tab(true)));
    REQUIRE(ring.current() == &view);
    REQUIRE(last.focused());
    REQUIRE(ring.handle_key(tab(true)));
    REQUIRE(first.focused());
    REQUIRE(ring.handle_key(tab(true)));
    REQUIRE(ring.current() == &previous);
  }

  REQUIRE(ring.focus_at(1, 0) == &view);
  REQUIRE(view.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(last.focused());
  CHECK_FALSE(first.focused());
  REQUIRE(view.on_event(pointer(1, 0, MouseAction::Release)));
  REQUIRE(ring.handle_key(PasteEvent{"mouse focus"}));
  CHECK(last.paste == "mouse focus");
  CHECK(first.paste.empty());
}

TEST_CASE("ScrollView rejects input while the focused nested layout is pending",
          "[scrollview][review-pending-input]") {
  Probe leaf, sibling;
  Screen screen{2, 1};
  ScrollView inner, middle, outer;
  REQUIRE(one(inner, leaf, {0, 0, 1, 4}));
  Widget* nested = &inner;
  SECTION("Direct nested recipient") {
  }
  SECTION("Pending layout below an otherwise valid viewport") {
    REQUIRE(one(middle, inner, {0, 0, 1, 1}));
    nested = &middle;
  }
  outer.set_geometry({0, 0, 2, 1});
  REQUIRE(outer.set_items(std::array{ScrollViewItem{nested, {0, 0, 1, 1}},
                                     ScrollViewItem{&sibling, {1, 0, 1, 1}}}));
  outer.draw(screen);
  FocusRing ring;
  ring.add(&outer);
  REQUIRE(ring.current() == &outer);
  REQUIRE(leaf.focused());

  leaf.decline_wheel = true;
  REQUIRE(outer.on_event(
      MouseEvent{.x = 0, .y = 0, .button = -1, .scroll_down = true}));
  REQUIRE(inner.offset() == 3);
  REQUIRE_FALSE(inner.hit_test(0, 0));
  CHECK_FALSE(ring.handle_key(PasteEvent{"pending"}));
  CHECK_FALSE(ring.handle_key(KeyEvent{.key = Key::Down}));
  CHECK(leaf.events == 1);
  CHECK(sibling.events == 0);
  CHECK_FALSE(sibling.focused());

  outer.draw(screen);
  CHECK(ring.current() == &outer);
  CHECK(inner.focused());
  CHECK(leaf.focused());
  CHECK_FALSE(sibling.focused());
  CHECK(leaf.events == 1);
  CHECK(sibling.events == 0);
  CHECK(ring.handle_key(PasteEvent{"ready"}));
  CHECK(leaf.paste == "ready");
  CHECK(sibling.paste.empty());
  CHECK_FALSE(ring.handle_key(KeyEvent{.key = Key::Down}));
  CHECK(leaf.events == 3);
  CHECK(sibling.events == 0);
}

TEST_CASE("A no-op ScrollView clamp retires observed stale geometry",
          "[scrollview][review-clamp]") {
  Probe child;
  Screen screen{1, 4};
  ScrollView view;
  const Rect drawn{0, 0, 1, 2};
  view.set_geometry(drawn);
  REQUIRE(one(view, child, {0, 0, 1, 5}));
  REQUIRE(view.set_offset(1));
  view.draw(screen);
  view.set_focused(true);
  REQUIRE(view.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(view.capturing());

  Widget& inherited = view;
  inherited.set_geometry({0, 0, 1, 4});
  REQUIRE(view.set_offset(3));
  REQUIRE(view.offset() == 1);
  inherited.set_geometry(drawn);

  CHECK_FALSE(view.capturing());
  CHECK_FALSE(view.hit_test(0, 0));
  CHECK(view.on_event(pointer(0, 0, MouseAction::Drag)));
  CHECK(child.events == 1);
  CHECK(child.resets == 1);
  view.draw(screen);
  CHECK(view.hit_test(0, 0));
  CHECK_FALSE(view.capturing());
  CHECK(child.resets == 1);
  CHECK_FALSE(view.on_event(pointer(0, 0, MouseAction::Release)));
  view.set_focused(false);
  CHECK(child.events == 1);
  CHECK(child.resets == 1);
}

TEST_CASE("Nested ScrollView paints repaired focus in the current frame",
          "[scrollview][review-focus-paint]") {
  Probe first, leaf, last;
  leaf.paint = [&](Screen& target, Rect r) {
    target.write_text(r.x, r.y, leaf.focused() ? "F" : "-", kFg, kBg);
  };
  Screen screen{1, 2};
  ScrollView inner, outer;
  REQUIRE(one(inner, leaf, {0, 0, 1, 1}));
  outer.set_geometry({0, 0, 1, 2});
  REQUIRE(outer.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 2}},
                                     ScrollViewItem{&inner, {0, 2, 1, 1}},
                                     ScrollViewItem{&last, {0, 3, 1, 1}}}));
  outer.draw(screen);
  outer.set_focused(true);
  REQUIRE(first.focused());
  REQUIRE(leaf.draws == 0);

  REQUIRE(outer.set_offset(2));
  outer.draw(screen);
  REQUIRE(leaf.draws == 1);
  REQUIRE(leaf.focused());
  CHECK_FALSE(first.focused());
  CHECK_FALSE(last.focused());
  CHECK(screen.text_at(0, 0) == "F");

  outer.draw(screen);
  CHECK(leaf.draws == 2);
  CHECK(screen.text_at(0, 0) == "F");
}

TEST_CASE("An independently ended nested capture cannot reset the next child",
          "[scrollview][review-ended-capture]") {
  Probe first, second;
  Screen screen{2, 1};
  ScrollView inner, outer;
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                     ScrollViewItem{&second, {0, 1, 1, 1}}}));
  outer.set_geometry({0, 0, 2, 1});
  REQUIRE(one(outer, inner, {0, 0, 2, 1}));
  outer.draw(screen);
  outer.set_focused(true);
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(outer.capturing());
  REQUIRE(inner.capturing());

  REQUIRE(inner.set_offset(1));
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(inner.capturing());
  CHECK(first.resets == 1);
  CHECK(second.resets == 0);

  outer.draw(screen);
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(inner.capturing());
  CHECK(first.resets == 2); // Hiding the old row has its own reset.
  CHECK(second.draws == 1);
  CHECK(second.resets == 0);

  outer.set_focused(false);
  CHECK(first.resets == 2);
  CHECK(second.resets == 0);
}

TEST_CASE(
    "Either direction reaches a nested ScrollView from the same neighbour",
    "[scrollview][review-traversal]") {
  Probe neighbour, first, last;
  Screen screen{2, 1};
  ScrollView inner, outer;
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                     ScrollViewItem{&last, {1, 0, 1, 1}}}));
  outer.set_geometry({0, 0, 2, 1});
  REQUIRE(one(outer, inner, {0, 0, 2, 1}));
  outer.draw(screen);
  FocusRing ring;
  ring.add(&neighbour);
  ring.add(&outer);
  REQUIRE(ring.current() == &neighbour);

  SECTION("Reverse and forward wraps select opposite boundaries") {
    REQUIRE(ring.handle_key(tab(true)));
    REQUIRE(ring.current() == &outer);
    CHECK(last.focused());
    CHECK_FALSE(first.focused());
    REQUIRE(ring.handle_key(tab(true)));
    CHECK(first.focused());
    REQUIRE(ring.handle_key(tab(true)));
    REQUIRE(ring.current() == &neighbour);

    REQUIRE(ring.handle_key(tab()));
    REQUIRE(ring.current() == &outer);
    CHECK(first.focused());
    REQUIRE(ring.handle_key(tab()));
    CHECK(last.focused());
    REQUIRE(ring.handle_key(tab()));
    REQUIRE(ring.current() == &neighbour);
    CHECK(neighbour.focus_calls == 5);
  }

  SECTION("Explicit selection preserves the remembered child and click chooses "
          "its own") {
    ring.focus_next();
    REQUIRE(first.focused());
    REQUIRE(ring.handle_key(tab()));
    REQUIRE(last.focused());
    REQUIRE(ring.focus(&neighbour));
    REQUIRE(ring.focus(&outer));
    REQUIRE(last.focused());
    outer.set_focused(false);
    outer.set_focused(true);
    REQUIRE(last.focused());
    REQUIRE(ring.focus(&neighbour));
    REQUIRE(ring.focus_at(0, 0) == &outer);
    REQUIRE(last.focused());
    REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
    REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Release)));
    REQUIRE(ring.handle_key(PasteEvent{"clicked"}));
    CHECK(first.paste == "clicked");
    CHECK(last.paste.empty());
  }
}

TEST_CASE("ScrollView sends local traversal direction into a nested view",
          "[scrollview][review-traversal]") {
  Probe before, first, last, after;
  Screen screen{4, 1};
  ScrollView inner, outer;
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                     ScrollViewItem{&last, {1, 0, 1, 1}}}));
  outer.set_geometry({0, 0, 4, 1});
  REQUIRE(outer.set_items(std::array{ScrollViewItem{&before, {0, 0, 1, 1}},
                                     ScrollViewItem{&inner, {1, 0, 2, 1}},
                                     ScrollViewItem{&after, {3, 0, 1, 1}}}));
  outer.draw(screen);
  outer.set_focused(true);
  REQUIRE(before.focused());

  REQUIRE(outer.on_event(pointer(3, 0, MouseAction::Press)));
  REQUIRE(outer.on_event(pointer(3, 0, MouseAction::Release)));
  REQUIRE(after.focused());
  REQUIRE(outer.on_event(tab(true)));
  REQUIRE(last.focused());
  REQUIRE(outer.on_event(tab(true)));
  REQUIRE(first.focused());
  REQUIRE(outer.on_event(tab(true)));
  REQUIRE(before.focused());
  REQUIRE(outer.on_event(tab()));
  CHECK(first.focused());
}

TEST_CASE("A sole focusable ScrollView wraps inside the FocusRing",
          "[scrollview][review-traversal]") {
  Probe first, last, before, after;
  Screen screen{2, 1};
  ScrollView view;
  view.set_geometry({0, 0, 2, 1});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                    ScrollViewItem{&last, {1, 0, 1, 1}}}));
  view.draw(screen);
  before.tabbable = after.tabbable = false;
  FocusRing ring;
  SECTION("Only registered member") {
    ring.add(&view);
  }
  SECTION("Ineligible siblings") {
    ring.add(&before);
    ring.add(&view);
    ring.add(&after);
  }
  REQUIRE(ring.current() == &view);
  REQUIRE(first.focused());

  const int first_calls = first.focus_calls;
  CHECK_FALSE(ring.handle_key(tab(false, KeyAction::Release)));
  CHECK(first.events == 0);
  first.take_tab = true;
  CHECK(ring.handle_key(tab()));
  CHECK(first.events == 1);
  CHECK(first.focus_calls == first_calls);
  REQUIRE(first.focused());
  first.take_tab = false;

  REQUIRE(ring.handle_key(tab()));
  REQUIRE(last.focused());
  REQUIRE(ring.handle_key(tab()));
  CHECK(ring.current() == &view);
  REQUIRE(first.focused());
  REQUIRE(ring.handle_key(tab(true)));
  CHECK(ring.current() == &view);
  REQUIRE(last.focused());
  ring.focus_next();
  CHECK(first.focused());
  ring.focus_prev();
  CHECK(last.focused());
  CHECK_FALSE(before.focused());
  CHECK_FALSE(after.focused());
}

TEST_CASE("FocusRing retains ordinary focus callback counts",
          "[scrollview][review-traversal]") {
  Probe first, second;
  FocusRing ring;
  ring.add(&first);
  ring.add(&second);
  REQUIRE(ring.current() == &first);
  CHECK(first.focus_calls == 1);
  CHECK(second.focus_calls == 0);

  second.tabbable = false;
  REQUIRE(ring.handle_key(tab()));
  ring.focus_prev();
  CHECK(ring.current() == &first);
  CHECK(first.focus_calls == 1);
  CHECK(second.focus_calls == 0);

  second.tabbable = true;
  REQUIRE(ring.handle_key(tab()));
  REQUIRE(ring.current() == &second);
  CHECK(first.focus_calls == 2);
  CHECK(second.focus_calls == 1);
  REQUIRE(ring.focus(&second));
  CHECK(second.focus_calls == 1);
  REQUIRE(ring.handle_key(tab(true)));
  CHECK(ring.current() == &first);
  CHECK(first.focus_calls == 3);
  CHECK(second.focus_calls == 2);
}

TEST_CASE("ScrollView paints visible focus before composing each slot",
          "[scrollview][review-focus-paint]") {
  Probe first, leaf, last, hidden;
  Screen screen{1, 2};
  ScrollView inner, middle, outer;
  Widget* replacement = &leaf;
  bool nested = false;
  SECTION("Direct replacement after scrolling") {
  }
  SECTION("Two nested levels in the newly visible slot") {
    REQUIRE(one(inner, leaf, {0, 0, 1, 1}));
    REQUIRE(one(middle, inner, {0, 0, 1, 1}));
    replacement = &middle;
    nested = true;
  }

  int paint_order = 0;
  leaf.paint = [&](Screen& target, Rect r) {
    CHECK(++paint_order == 1);
    CHECK(target.cols() == 1);
    CHECK(target.rows() == 1);
    CHECK_FALSE(outer.hit_test(0, 0));
    target.write_text(r.x, r.y, leaf.focused() ? "F" : "-", kFg, kBg);
  };
  last.paint = [&](Screen&, Rect) {
    CHECK(++paint_order == 2);
    CHECK_FALSE(outer.hit_test(0, 0));
    if (nested) {
      CHECK_FALSE(middle.hit_test(0, 0));
      CHECK_FALSE(inner.hit_test(0, 0));
    }
  };

  outer.set_geometry({0, 0, 1, 2});
  REQUIRE(outer.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 2}},
                                     ScrollViewItem{replacement, {0, 2, 1, 1}},
                                     ScrollViewItem{&last, {0, 3, 1, 1}},
                                     ScrollViewItem{&hidden, {0, 4, 1, 1}}}));
  outer.draw(screen);
  outer.set_focused(true);
  REQUIRE(first.focused());
  REQUIRE(leaf.draws == 0);

  REQUIRE(outer.set_offset(2));
  outer.draw(screen);
  CHECK(screen.text_at(0, 0) == "F");
  CHECK(outer.hit_test(0, 0));
  CHECK(leaf.focused());
  CHECK(leaf.focus_calls == 1);
  CHECK(first.focus_calls == 2);
  CHECK(first.draws == 1);
  CHECK(leaf.draws == 1);
  CHECK(last.draws == 1);
  CHECK(last.focus_calls == 0);
  CHECK(hidden.draws == 0);
  CHECK(hidden.focus_calls == 0);
}

TEST_CASE("ScrollView retires a nested focus target whose scratch is rejected",
          "[scrollview][review-focus-paint]") {
  Probe first, rejected, fallback;
  Screen screen{1, 2};
  ScrollView inner, outer;
  rejected.paint = [](Screen& target, Rect) {
    auto moved = std::move(target);
    CHECK(moved.cols() == 1);
  };
  REQUIRE(one(inner, rejected, {0, 0, 1, 1}));
  outer.set_geometry({0, 0, 1, 2});
  REQUIRE(outer.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 2}},
                                     ScrollViewItem{&inner, {0, 2, 1, 1}},
                                     ScrollViewItem{&fallback, {0, 3, 1, 1}}}));
  outer.draw(screen);
  outer.set_focused(true);
  REQUIRE(first.focused());
  REQUIRE(rejected.draws == 0);

  REQUIRE(outer.set_offset(2));
  outer.draw(screen);
  CHECK(rejected.draws == 1);
  CHECK(fallback.draws == 1);
  CHECK(rejected.resets == 1);
  CHECK_FALSE(rejected.focused());
  CHECK_FALSE(inner.focusable());
  CHECK_FALSE(outer.hit_test(0, 0));
  CHECK(screen.text_at(0, 0).empty());
  CHECK(fallback.focused());
  CHECK(fallback.focus_calls == 1);
  CHECK(outer.on_event(PasteEvent{"fallback"}));
  CHECK(fallback.paste == "fallback");
  CHECK(rejected.events == 0);
}

TEST_CASE("Pending interior ScrollView focus holds outer tab traversal",
          "[scrollview][review-pending-tab]") {
  for (const bool reverse : {false, true}) {
    for (const bool multiple_members : {false, true}) {
      DYNAMIC_SECTION((reverse ? "Shift+Tab" : "Tab")
                      << (multiple_members ? " with another ring member"
                                           : " with a sole ring member")) {
        Probe first, pending, last, unrelated;
        Screen screen{3, 1};
        ScrollView inner, outer;
        REQUIRE(one(inner, pending, {0, 0, 1, 4}));
        outer.set_geometry({0, 0, 3, 1});
        REQUIRE(
            outer.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                       ScrollViewItem{&inner, {1, 0, 1, 1}},
                                       ScrollViewItem{&last, {2, 0, 1, 1}}}));
        outer.draw(screen);
        FocusRing ring;
        ring.add(&outer);
        if (multiple_members) ring.add(&unrelated);
        REQUIRE(first.focused());
        REQUIRE(ring.handle_key(tab()));
        REQUIRE(pending.focused());
        pending.decline_wheel = true;
        REQUIRE(outer.on_event(
            MouseEvent{.x = 1, .y = 0, .button = -1, .scroll_down = true}));
        REQUIRE(inner.offset() == 3);
        REQUIRE_FALSE(inner.hit_test(0, 0));

        CHECK_FALSE(ring.handle_key(tab(reverse, KeyAction::Release)));
        CHECK_FALSE(ring.handle_key(PasteEvent{"stale"}));
        CHECK_FALSE(ring.handle_key(KeyEvent{.key = Key::Down}));
        CHECK(ring.handle_key(tab(reverse)));
        CHECK(ring.current() == &outer);
        CHECK(pending.focused());
        CHECK_FALSE(first.focused());
        CHECK_FALSE(last.focused());
        CHECK_FALSE(unrelated.focused());
        CHECK(pending.events == 1);
        CHECK(last.events == 0);
        CHECK(unrelated.events == 0);

        outer.draw(screen);
        REQUIRE(ring.current() == &outer);
        REQUIRE(pending.focused());
        REQUIRE(ring.handle_key(tab(reverse)));
        CHECK(ring.current() == &outer);
        CHECK((reverse ? first : last).focused());
        CHECK_FALSE(pending.focused());
        CHECK(pending.events == 2);
        CHECK(pending.paste.empty());
      }
    }
  }
}

TEST_CASE("ScrollView cancels capture when its recipient loses focus",
          "[scrollview][review-focus-capture]") {
  Probe first, last;
  Screen screen{2, 1};
  ScrollView view;
  view.set_geometry({0, 0, 2, 1});
  REQUIRE(view.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                    ScrollViewItem{&last, {1, 0, 1, 1}}}));
  view.draw(screen);
  FocusRing ring;
  ring.add(&view);

  int x = 0;
  SECTION("Local move") {
  }
  SECTION("Sole-member wrap") {
    x = 1;
  }
  Probe& captured = x == 0 ? first : last;
  Probe& next = x == 0 ? last : first;
  REQUIRE(view.on_event(pointer(x, 0, MouseAction::Press)));
  REQUIRE(view.capturing());
  REQUIRE(captured.focused());

  REQUIRE(ring.handle_key(tab()));
  CHECK(ring.current() == &view);
  CHECK_FALSE(captured.focused());
  CHECK(next.focused());
  CHECK_FALSE(view.capturing());
  CHECK(captured.resets == 1);
  CHECK(next.resets == 0);
  CHECK_FALSE(view.on_event(pointer(x, 0, MouseAction::Drag)));
  CHECK_FALSE(view.on_event(pointer(1 - x, 0, MouseAction::Release)));
  CHECK(captured.events == 2); // Press and Tab.
  CHECK(next.events == 0);

  REQUIRE(view.on_event(pointer(1 - x, 0, MouseAction::Press)));
  REQUIRE(view.on_event(pointer(1 - x, 0, MouseAction::Release)));
  CHECK(captured.resets == 1);
  CHECK(next.resets == 0);
}

TEST_CASE("A detached ScrollView cannot reuse its previously drawn geometry",
          "[scrollview][review-retired-layout]") {
  Probe leaf;
  ScrollView inner, outer;
  Screen screen{2, 1};
  outer.set_geometry({0, 0, 2, 1});
  REQUIRE(one(inner, leaf, {0, 0, 2, 1}));
  REQUIRE(one(outer, inner, {0, 0, 2, 1}));
  outer.draw(screen);
  outer.set_focused(true);

  REQUIRE(outer.hit_test_tree(1, 0));
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(outer.capturing());
  REQUIRE(inner.capturing());
  REQUIRE(leaf.focused());
  const Rect old_bounds = inner.rect();

  REQUIRE(outer.set_items({}));
  outer.draw(screen);
  // The detached view has yet to observe its empty geometry.
  inner.set_geometry(old_bounds);

  CHECK_FALSE(inner.hit_test_tree(1, 0));
  CHECK_FALSE(inner.focusable());
  inner.set_focused(true);
  CHECK_FALSE(leaf.focused());
  CHECK_FALSE(inner.on_event(pointer(1, 0, MouseAction::Press)));
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(leaf.focused());
  CHECK(leaf.events == 1);
  CHECK(leaf.resets == 1);
  CHECK(leaf.draws == 1);

  Screen empty{0, 1};
  inner.draw(empty);
  CHECK_FALSE(leaf.focused());
  CHECK(leaf.draws == 1);

  inner.draw(screen);
  CHECK(leaf.draws == 2);
  CHECK(leaf.focused());
  REQUIRE(inner.hit_test_tree(1, 0));
  REQUIRE(inner.on_event(pointer(1, 0, MouseAction::Press)));
  CHECK(inner.capturing());
}

TEST_CASE("Hiding a nested ScrollView retires all of its visible view layouts",
          "[scrollview][review-retired-layout]") {
  Probe leaf, never_visible, sibling;
  ScrollView nested, inner, outer;
  Screen screen{3, 1}, clipped{1, 1};
  constexpr Rect sibling_slot{0, 0, 1, 2};
  constexpr Rect inner_slot{1, 0, 1, 1};
  REQUIRE(nested.set_items(
      std::array{ScrollViewItem{&leaf, {0, 0, 1, 1}},
                 ScrollViewItem{&never_visible, {0, 1, 1, 1}}}));
  REQUIRE(one(inner, nested, {0, 0, 1, 1}));
  outer.set_geometry({0, 0, 3, 1});
  const std::array items{ScrollViewItem{&sibling, sibling_slot},
                         ScrollViewItem{&inner, inner_slot}};
  REQUIRE(outer.set_items(items));
  outer.draw(screen);
  outer.set_focused(true);

  REQUIRE(outer.hit_test_tree(1, 0));
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(outer.capturing());
  REQUIRE(inner.capturing());
  REQUIRE(nested.capturing());
  REQUIRE(leaf.focused());
  const Rect inner_bounds = inner.rect();
  const Rect nested_bounds = nested.rect();

  int resets = 1;
  const char* boundary = "";
  Screen* hidden_frame = &screen;
  SECTION("Detach only the inner root") {
    boundary = "detach";
    REQUIRE(one(outer, sibling, sibling_slot));
  }
  SECTION("Scroll the inner root out of the viewport") {
    boundary = "scroll";
    REQUIRE(outer.set_offset(1));
    // Changing the offset cancels the gesture before the later hide.
    REQUIRE(leaf.resets == 1);
    resets = 2;
  }
  SECTION("Clip the inner root off the physical screen") {
    boundary = "clip";
    hidden_frame = &clipped;
  }
  CAPTURE(boundary);

  outer.draw(*hidden_frame);
  inner.set_geometry(inner_bounds);
  nested.set_geometry(nested_bounds);

  CHECK_FALSE(inner.hit_test_tree(0, 0));
  CHECK_FALSE(nested.hit_test_tree(0, 0));
  CHECK_FALSE(inner.focusable());
  CHECK_FALSE(nested.focusable());
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(nested.capturing());
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(leaf.focused());
  CHECK(leaf.events == 1);
  CHECK(leaf.resets == resets);
  CHECK(leaf.focus_calls == 2);
  CHECK(leaf.draws == 1);
  CHECK(never_visible.resets == 0);
  CHECK(never_visible.draws == 0);
  CHECK(sibling.draws == 2);
  CHECK(sibling.resets == 0);
  REQUIRE(outer.hit_test_tree(0, 0));
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Release)));

  outer.draw(*hidden_frame);
  CHECK(leaf.draws == 1);
  CHECK(leaf.resets == resets);
  CHECK_FALSE(inner.hit_test_tree(0, 0));
  CHECK_FALSE(nested.hit_test_tree(0, 0));

  REQUIRE(outer.set_items(items));
  REQUIRE(outer.set_offset(0));
  outer.draw(screen);
  CHECK(leaf.draws == 2);
  REQUIRE(outer.hit_test_tree(1, 0));
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Press)));
  CHECK(leaf.events == 2);
  CHECK(leaf.focused());
  CHECK(nested.capturing());
}

TEST_CASE("Attaching a drawn ScrollView retires its independent layout",
          "[scrollview][review-retired-layout]") {
  Probe first, selected;
  ScrollView nested, inner, outer;
  Screen screen{2, 1};
  constexpr Rect bounds{0, 0, 2, 1};
  inner.set_geometry(bounds);
  REQUIRE(one(nested, selected, {0, 0, 1, 1}));
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                     ScrollViewItem{&nested, {1, 0, 1, 1}}}));
  inner.draw(screen);
  inner.set_focused(true);
  REQUIRE(inner.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(inner.on_event(pointer(1, 0, MouseAction::Release)));
  REQUIRE(inner.hit_test_tree(1, 0));
  REQUIRE(nested.hit_test_tree(0, 0));
  REQUIRE(selected.focused());

  outer.set_geometry(bounds);
  REQUIRE(one(outer, inner, bounds));
  inner.set_geometry(bounds);

  CHECK_FALSE(inner.hit_test_tree(1, 0));
  CHECK_FALSE(inner.focusable());
  CHECK_FALSE(nested.hit_test_tree(0, 0));
  CHECK_FALSE(inner.on_event(pointer(1, 0, MouseAction::Press)));
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(selected.focused());
  CHECK(selected.events == 2);
  CHECK(selected.draws == 1);
  CHECK(first.resets == 0);
  CHECK(selected.resets == 0);

  outer.draw(screen);
  outer.set_focused(true);
  CHECK(selected.focused());
  CHECK_FALSE(first.focused());
  CHECK(selected.draws == 2);
  REQUIRE(outer.hit_test_tree(1, 0));
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Press)));
  CHECK(selected.events == 3);
}

TEST_CASE("Resetting a visible nested ScrollView preserves its drawn routing",
          "[scrollview][review-retired-layout]") {
  Probe leaf;
  ScrollView inner, outer;
  Screen screen{1, 1};
  outer.set_geometry({0, 0, 1, 1});
  REQUIRE(one(inner, leaf, {0, 0, 1, 1}));
  REQUIRE(one(outer, inner, {0, 0, 1, 1}));
  outer.draw(screen);
  outer.set_focused(true);
  REQUIRE(outer.hit_test_tree(0, 0));
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(outer.capturing());
  REQUIRE(inner.capturing());

  outer.reset_transient();
  CHECK(leaf.resets == 1);
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(inner.capturing());
  CHECK(leaf.focused());
  CHECK(inner.focusable());
  CHECK(inner.hit_test_tree(0, 0));
  REQUIRE(outer.hit_test_tree(0, 0));
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  CHECK(leaf.events == 2);
  CHECK(leaf.draws == 1);
  CHECK(outer.capturing());
}

TEST_CASE("Clipping a captured descendant resets it once during the hide",
          "[scrollview][review-retired-layout]") {
  Probe sibling, leaf;
  ScrollView nested, inner, outer;
  Screen full{2, 1}, clipped{1, 1};
  outer.set_geometry({0, 0, 2, 1});
  REQUIRE(one(nested, leaf, {0, 0, 1, 1}));
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&sibling, {0, 0, 1, 1}},
                                     ScrollViewItem{&nested, {1, 0, 1, 1}}}));
  REQUIRE(one(outer, inner, {0, 0, 2, 1}));
  outer.draw(full);
  outer.set_focused(true);
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(outer.capturing());
  REQUIRE(leaf.focused());
  const Rect old_bounds = nested.rect();

  outer.draw(clipped);
  nested.set_geometry(old_bounds);

  CHECK_FALSE(nested.hit_test_tree(0, 0));
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(nested.capturing());
  CHECK_FALSE(leaf.focused());
  CHECK(leaf.draws == 1);
  CHECK(leaf.events == 1);
  CHECK(leaf.resets == 1);
  CHECK(sibling.focused());
  CHECK(sibling.resets == 0);
  REQUIRE(inner.hit_test_tree(0, 0));
  REQUIRE(outer.hit_test_tree(0, 0));
}

namespace {

class FeedbackLeaf final : public Widget {
 public:
  int draws{0}, resets{0}, presses{0}, drags{0}, releases{0};
  bool feedback{false};
  bool tabbable{false};

  auto draw(Screen& screen) -> void override {
    ++draws;
    screen.write_text(rect().x, rect().y, feedback ? "!" : ".", kFg, kBg);
  }

  auto on_event(const Event& event) -> bool override {
    const auto* mouse = std::get_if<MouseEvent>(&event);
    if (!mouse) return false;
    switch (mouse->action()) {
      case MouseAction::Press:
        ++presses;
        feedback = true;
        return true;
      case MouseAction::Drag: ++drags; return true;
      case MouseAction::Release: ++releases; return true;
      default: return false;
    }
  }

  auto reset_transient() -> void override {
    ++resets;
    feedback = false;
  }

  auto focusable() const -> bool override { return tabbable; }
};

} // namespace

TEST_CASE("First hidden placement retires an independently drawn ScrollView",
          "[scrollview][review-adoption]") {
  FeedbackLeaf leaf;
  ScrollView inner, outer;
  Screen screen{1, 1};
  constexpr Rect viewport{0, 0, 1, 1};
  inner.set_geometry(viewport);
  REQUIRE(one(inner, leaf, viewport));
  inner.draw(screen);
  REQUIRE(leaf.rect() == viewport);
  REQUIRE_FALSE(inner.focused());
  REQUIRE_FALSE(inner.focusable());
  REQUIRE(inner.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(inner.capturing());
  REQUIRE(leaf.feedback);

  int releases = 0;
  SECTION("Outstanding capture") {
  }
  SECTION("Completed press with transient feedback") {
    REQUIRE(inner.on_event(pointer(0, 0, MouseAction::Release)));
    REQUIRE_FALSE(inner.capturing());
    REQUIRE(leaf.feedback);
    releases = 1;
  }

  outer.set_geometry(viewport);
  REQUIRE(one(outer, inner, {0, 1, 1, 1}));
  REQUIRE(outer.offset() == 0);
  outer.draw(screen);
  CHECK(leaf.rect().empty());
  CHECK(leaf.resets == 1);
  CHECK_FALSE(leaf.feedback);
  CHECK(leaf.draws == 1);
  CHECK_FALSE(inner.hit_test_tree(0, 0));
  CHECK_FALSE(outer.hit_test_tree(0, 0));
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(outer.on_event(pointer(0, 0, MouseAction::Release)));
  CHECK(leaf.releases == releases);

  outer.draw(screen);
  CHECK(leaf.rect().empty());
  CHECK(leaf.resets == 1);
  CHECK(leaf.draws == 1);

  REQUIRE(outer.set_offset(1));
  outer.draw(screen);
  CHECK(screen.text_at(0, 0) == ".");
  CHECK(leaf.rect() == viewport);
  CHECK(leaf.resets == 1);
  CHECK(leaf.draws == 2);
  REQUIRE(outer.hit_test_tree(0, 0));
  CHECK_FALSE(outer.on_event(pointer(0, 0, MouseAction::Drag)));
  CHECK_FALSE(outer.on_event(pointer(0, 0, MouseAction::Release)));
  CHECK(leaf.presses == 1);
  CHECK(leaf.drags == 0);
  CHECK(leaf.releases == releases);
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(outer.capturing());
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Release)));
  CHECK(leaf.presses == 2);
  CHECK(leaf.releases == releases + 1);
}

TEST_CASE("First visible placement preserves selection and ends old capture",
          "[scrollview][review-adoption]") {
  Probe first;
  FeedbackLeaf selected;
  selected.tabbable = true;
  ScrollView inner, outer;
  Screen screen{2, 1};
  constexpr Rect bounds{0, 0, 2, 1};
  inner.set_geometry(bounds);
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&first, {0, 0, 1, 1}},
                                     ScrollViewItem{&selected, {1, 0, 1, 1}}}));
  inner.draw(screen);
  inner.set_focused(true);
  REQUIRE(inner.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(inner.capturing());
  REQUIRE(selected.focused());

  int releases = 0;
  SECTION("Outstanding capture") {
  }
  SECTION("Completed press") {
    REQUIRE(inner.on_event(pointer(1, 0, MouseAction::Release)));
    REQUIRE_FALSE(inner.capturing());
    releases = 1;
  }

  outer.set_geometry(bounds);
  REQUIRE(one(outer, inner, bounds));
  CHECK_FALSE(selected.focused());
  CHECK_FALSE(inner.hit_test_tree(1, 0));
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(inner.on_event(pointer(1, 0, MouseAction::Release)));
  CHECK(selected.draws == 1);
  CHECK(selected.resets == 0);
  CHECK(selected.releases == releases);

  outer.draw(screen);
  outer.set_focused(true);
  CHECK(selected.focused());
  CHECK_FALSE(first.focused());
  CHECK(first.draws == 2);
  CHECK(first.resets == 0);
  CHECK(selected.draws == 2);
  CHECK(selected.resets == 1 - releases);
  CHECK(screen.text_at(1, 0) == (releases ? "!" : "."));
  REQUIRE(outer.hit_test_tree(1, 0));
  CHECK_FALSE(outer.capturing());
  CHECK_FALSE(outer.on_event(pointer(1, 0, MouseAction::Release)));
  CHECK(selected.presses == 1);
  CHECK(selected.releases == releases);
  outer.draw(screen);
  CHECK(selected.draws == 3);
  CHECK(selected.resets == 1 - releases);
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Press)));
  REQUIRE(outer.on_event(pointer(1, 0, MouseAction::Release)));
  CHECK(selected.presses == 2);
  CHECK(selected.releases == releases + 1);
}

TEST_CASE("First hidden ancestor retires a deeper drawn ScrollView",
          "[scrollview][review-adoption]") {
  FeedbackLeaf leaf;
  leaf.tabbable = true;
  Probe sibling, never_visible;
  ScrollView inner, middle, outer;
  Screen screen{1, 1};
  constexpr Rect viewport{0, 0, 1, 1};
  constexpr Rect hidden{0, 1, 1, 1};
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&leaf, viewport},
                                     ScrollViewItem{&never_visible, hidden}}));

  SECTION("The intermediate view drew its descendant") {
    middle.set_geometry(viewport);
    REQUIRE(one(middle, inner, viewport));
    middle.draw(screen);
    middle.set_focused(true);
    REQUIRE(middle.on_event(pointer(0, 0, MouseAction::Press)));
    REQUIRE(middle.capturing());
    REQUIRE(inner.capturing());
    REQUIRE(leaf.focused());
  }
  SECTION("The intermediate view has yet to place its drawn child") {
    inner.set_geometry(viewport);
    inner.draw(screen);
    inner.set_focused(true);
    REQUIRE(inner.on_event(pointer(0, 0, MouseAction::Press)));
    REQUIRE(inner.capturing());
    REQUIRE(leaf.focused());
    REQUIRE(one(middle, inner, viewport));
  }

  outer.set_geometry(viewport);
  REQUIRE(outer.set_items(std::array{ScrollViewItem{&sibling, viewport},
                                     ScrollViewItem{&middle, hidden}}));
  REQUIRE(outer.set_items(std::array{ScrollViewItem{&middle, hidden},
                                     ScrollViewItem{&sibling, viewport}}));
  CHECK(leaf.resets == 0);
  CHECK_FALSE(leaf.focused());
  outer.draw(screen);
  CHECK(leaf.rect().empty());
  CHECK(leaf.draws == 1);
  CHECK(leaf.resets == 1);
  CHECK_FALSE(leaf.feedback);
  CHECK_FALSE(leaf.focused());
  CHECK_FALSE(inner.hit_test_tree(0, 0));
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(middle.capturing());
  CHECK(never_visible.draws == 0);
  CHECK(never_visible.resets == 0);
  CHECK(sibling.draws == 1);
  CHECK(sibling.resets == 0);

  REQUIRE(outer.set_offset(1));
  outer.draw(screen);
  CHECK(screen.text_at(0, 0) == ".");
  CHECK(leaf.draws == 2);
  CHECK(leaf.resets == 1);
  CHECK_FALSE(outer.on_event(pointer(0, 0, MouseAction::Release)));
  CHECK(leaf.releases == 0);
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  CHECK(leaf.presses == 2);
  CHECK(outer.capturing());
}

TEST_CASE("Removal settles a pending ScrollView adoption before any placement",
          "[scrollview][review-adoption]") {
  FeedbackLeaf leaf;
  ScrollView inner, outer;
  Screen screen{1, 1};
  constexpr Rect viewport{0, 0, 1, 1};
  const std::array items{ScrollViewItem{&inner, {0, 1, 1, 1}}};
  const std::array invalid{items[0], ScrollViewItem{nullptr, viewport}};
  inner.set_geometry(viewport);
  outer.set_geometry(viewport);
  REQUIRE(one(inner, leaf, viewport));
  inner.draw(screen);
  REQUIRE(inner.on_event(pointer(0, 0, MouseAction::Press)));

  REQUIRE_FALSE(outer.set_items(invalid));
  CHECK(inner.hit_test_tree(0, 0));
  CHECK(inner.capturing());
  CHECK(leaf.rect() == viewport);
  CHECK(leaf.resets == 0);

  REQUIRE(outer.set_items(items));
  REQUIRE_FALSE(outer.set_items(invalid));
  REQUIRE(outer.set_items(items));
  REQUIRE(one(outer, inner, viewport));
  CHECK_FALSE(inner.hit_test_tree(0, 0));
  CHECK_FALSE(inner.capturing());
  CHECK_FALSE(inner.on_event(pointer(0, 0, MouseAction::Drag)));
  CHECK(leaf.draws == 1);
  CHECK(leaf.resets == 0);
  CHECK(leaf.drags == 0);

  REQUIRE(outer.set_items({}));
  REQUIRE(outer.set_items({}));
  CHECK(leaf.rect().empty());
  CHECK(leaf.resets == 1);
  CHECK_FALSE(leaf.feedback);
  CHECK(leaf.draws == 1);
  inner.set_geometry(viewport);
  CHECK_FALSE(inner.hit_test_tree(0, 0));
  outer.draw(screen);
  CHECK(leaf.resets == 1);
  inner.draw(screen);
  CHECK(screen.text_at(0, 0) == ".");
  CHECK(leaf.draws == 2);
  CHECK_FALSE(inner.on_event(pointer(0, 0, MouseAction::Release)));
  CHECK(leaf.releases == 0);
  REQUIRE(inner.on_event(pointer(0, 0, MouseAction::Press)));
  CHECK(leaf.presses == 2);
}

TEST_CASE("Hidden ScrollView retirement follows late descendant attachment",
          "[scrollview][review-nested-retirement]") {
  struct Order {
    const char* name;
    bool descendant_first;
    bool previously_hidden;
  };
  constexpr std::array orders{
      Order{"descendant first", true, false},
      Order{"ancestor first", false, false},
      Order{"deeper ancestor already hidden", false, true}};
  for (const auto& order : orders) {
    for (const bool complete : {false, true}) {
      for (const bool remove : {false, true}) {
        DYNAMIC_SECTION(order.name
                        << ", " << (complete ? "completed" : "active") << ", "
                        << (remove ? "remove" : "reveal")) {
          FeedbackLeaf leaf, sibling, never_visible;
          ScrollView inner, middle, branch, outer;
          Screen screen{1, 1};
          constexpr Rect viewport{0, 0, 1, 1};
          constexpr Rect hidden{0, 1, 1, 1};
          auto& head = order.previously_hidden ? branch : middle;
          const std::array items{ScrollViewItem{&sibling, viewport},
                                 ScrollViewItem{&head, hidden}};
          const std::array invalid{items[0], ScrollViewItem{nullptr, hidden}};

          inner.set_geometry(viewport);
          outer.set_geometry(viewport);
          REQUIRE(inner.set_items(
              std::array{ScrollViewItem{&leaf, viewport},
                         ScrollViewItem{&never_visible, hidden}}));
          inner.draw(screen);
          REQUIRE(inner.on_event(pointer(0, 0, MouseAction::Press)));
          if (complete)
            REQUIRE(inner.on_event(pointer(0, 0, MouseAction::Release)));
          REQUIRE(inner.capturing() == !complete);
          REQUIRE(leaf.feedback);
          REQUIRE(leaf.rect() == viewport);

          if (order.descendant_first) {
            REQUIRE(one(middle, inner, viewport));
            REQUIRE(outer.set_items(items));
          } else {
            REQUIRE(outer.set_items(items));
            if (order.previously_hidden) {
              REQUIRE(one(branch, middle, viewport));
              outer.draw(screen);
              REQUIRE(sibling.rect() == viewport);
              REQUIRE(leaf.rect() == viewport);
            }
            REQUIRE(one(middle, inner, viewport));
          }

          REQUIRE_FALSE(outer.set_items(invalid));
          REQUIRE(outer.set_items(items));
          CHECK(leaf.resets == 0);
          CHECK_FALSE(inner.capturing());
          CHECK_FALSE(inner.hit_test_tree(0, 0));
          const int sibling_draws = sibling.draws;

          if (remove) {
            REQUIRE(one(outer, sibling, viewport));
          } else {
            outer.draw(screen);
            CHECK(sibling.draws == sibling_draws + 1);
            CHECK(sibling.rect() == viewport);
            CHECK(screen.text_at(0, 0) == ".");
          }
          CHECK(leaf.rect().empty());
          CHECK(leaf.resets == 1);
          CHECK_FALSE(leaf.feedback);
          CHECK(leaf.draws == 1);
          CHECK(sibling.resets == 0);
          CHECK(never_visible.draws == 0);
          CHECK(never_visible.resets == 0);

          if (remove) outer.draw(screen);
          REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
          REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Release)));
          CHECK(sibling.presses == 1);
          CHECK(sibling.releases == 1);
          outer.draw(screen);
          CHECK(screen.text_at(0, 0) == "!");
          CHECK(leaf.rect().empty());
          CHECK(leaf.resets == 1);
          CHECK(leaf.draws == 1);
          CHECK(sibling.resets == 0);
          CHECK(never_visible.resets == 0);

          if (remove) {
            head.set_geometry(viewport);
            head.draw(screen);
          } else {
            REQUIRE(outer.set_offset(1));
            outer.draw(screen);
          }
          auto& route = remove ? head : outer;
          CHECK(screen.text_at(0, 0) == ".");
          CHECK(leaf.rect() == viewport);
          CHECK(leaf.resets == 1);
          CHECK(leaf.draws == 2);
          CHECK_FALSE(route.on_event(pointer(0, 0, MouseAction::Release)));
          CHECK(leaf.releases == static_cast<int>(complete));
          REQUIRE(route.on_event(pointer(0, 0, MouseAction::Press)));
          REQUIRE(route.on_event(pointer(0, 0, MouseAction::Release)));
          CHECK(leaf.presses == 2);
          CHECK(leaf.releases == static_cast<int>(complete) + 1);
        }
      }
    }
  }
}

namespace {

class DirtyLeaf final : public Widget {
 public:
  int presses{0};

  auto draw(Screen& screen) -> void override {
    const Rect bounds = rect();
    constexpr std::string_view rows = "abcd";
    for (int row = 0; row < bounds.h; ++row)
      screen.write_text(bounds.x, bounds.y + row,
                        m_feedback ? "!" : rows.substr(row, 1), kFg, kBg);
    clear_dirty();
  }

  auto on_event(const Event& event) -> bool override {
    if (const auto* mouse = std::get_if<MouseEvent>(&event)) {
      if (mouse->action() == MouseAction::Press) ++presses;
      if (mouse->action() == MouseAction::Drag) set_feedback(true);
      if (mouse->action() == MouseAction::Release) set_feedback(false);
      if (mouse->action() == MouseAction::Move) {
        set_feedback(true);
        return false;
      }
      return mouse->action() != MouseAction::Wheel;
    }
    if (const auto* key = std::get_if<KeyEvent>(&event)) {
      if (key->key == Key::Enter) set_feedback(true);
      return true;
    }
    return false;
  }

  auto on_tick(std::chrono::duration<double> dt) -> void override {
    if (dt.count() > 0) set_feedback(true);
  }

  auto reset_transient() -> void override { set_feedback(false); }

 private:
  auto set_feedback(bool feedback) -> void {
    if (m_feedback == feedback) return;
    m_feedback = feedback;
    mark_dirty();
  }

  bool m_feedback{false};
};

} // namespace

TEST_CASE("A nested wheel redraws through the outer dirty hint",
          "[scrollview][review-nested-wheel]") {
  DirtyLeaf leaf;
  ScrollView inner, middle, outer;
  Screen screen{1, 1};
  constexpr Rect viewport{0, 0, 1, 1};
  REQUIRE(one(inner, leaf, {0, 0, 1, 4}));
  outer.set_geometry(viewport);
  SECTION("One forwarding view") {
    REQUIRE(one(outer, inner, viewport));
  }
  SECTION("Two forwarding views") {
    REQUIRE(one(middle, inner, viewport));
    REQUIRE(one(outer, middle, viewport));
  }

  outer.draw(screen);
  outer.draw(screen);
  REQUIRE_FALSE(outer.dirty());
  REQUIRE_FALSE(inner.dirty());
  REQUIRE_FALSE(leaf.dirty());
  REQUIRE(screen.text_at(0, 0) == "a");
  REQUIRE(outer.hit_test_tree(0, 0));

  const MouseEvent down{.x = 0, .y = 0, .button = -1, .scroll_down = true};
  REQUIRE(outer.on_event(down));
  REQUIRE(inner.offset() == 3);
  CHECK(outer.offset() == 0);
  CHECK(outer.dirty());
  if (outer.dirty()) outer.draw(screen);
  CHECK(screen.text_at(0, 0) == "d");
  CHECK(outer.hit_test_tree(0, 0));

  // Recover after a missed redraw so the clamped-event control can still run.
  outer.draw(screen);
  CHECK_FALSE(outer.dirty());
  CHECK_FALSE(inner.dirty());
  REQUIRE(outer.on_event(down));
  CHECK(inner.offset() == 3);
  CHECK_FALSE(outer.dirty());
  CHECK_FALSE(inner.dirty());
  CHECK(screen.text_at(0, 0) == "d");
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Release)));
  CHECK(leaf.presses == 1);
}

TEST_CASE("Visible nested dispatch shares dirty changes with the outer view",
          "[scrollview][review-nested-dispatch]") {
  DirtyLeaf leaf, hidden;
  ScrollView inner, outer;
  Screen screen{1, 1};
  constexpr Rect viewport{0, 0, 1, 1};
  REQUIRE(inner.set_items(std::array{ScrollViewItem{&leaf, viewport},
                                     ScrollViewItem{&hidden, {0, 1, 1, 1}}}));
  REQUIRE(one(outer, inner, viewport));
  outer.set_geometry(viewport);
  outer.draw(screen);
  outer.set_focused(true);
  outer.draw(screen);
  REQUIRE(leaf.focused());
  REQUIRE_FALSE(outer.dirty());
  REQUIRE_FALSE(inner.dirty());
  REQUIRE_FALSE(leaf.dirty());
  REQUIRE(hidden.dirty());
  REQUIRE(screen.text_at(0, 0) == "a");
  REQUIRE(outer.on_event(KeyEvent{.key = Key::Escape}));
  CHECK_FALSE(outer.dirty());

  SECTION("Handled key changes the cell") {
    REQUIRE(outer.on_event(KeyEvent{.key = Key::Enter}));
  }
  SECTION("Unhandled pointer motion changes the cell") {
    CHECK_FALSE(outer.on_event(MouseEvent{.x = 0, .y = 0, .button = 3}));
  }
  SECTION("Capture forwards drag and release") {
    REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
    REQUIRE(outer.capturing());
    CHECK_FALSE(outer.dirty());
    REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Drag)));
    CHECK(leaf.dirty());
    CHECK(inner.dirty());
    CHECK(outer.dirty());
    outer.draw(screen);
    REQUIRE(screen.text_at(0, 0) == "!");
    REQUIRE(outer.capturing());
    REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Release)));
    CHECK_FALSE(outer.capturing());
    CHECK(leaf.dirty());
    CHECK(inner.dirty());
    CHECK(outer.dirty());
    if (outer.dirty()) outer.draw(screen);
    CHECK(screen.text_at(0, 0) == "a");
    return;
  }
  SECTION("Tick changes the cell") {
    outer.on_tick(std::chrono::duration<double>{0});
    CHECK_FALSE(outer.dirty());
    outer.on_tick(std::chrono::duration<double>{1});
  }

  REQUIRE(leaf.dirty());
  CHECK(inner.dirty());
  CHECK(outer.dirty());
  if (outer.dirty()) outer.draw(screen);
  CHECK(screen.text_at(0, 0) == "!");
  outer.draw(screen);
  CHECK_FALSE(outer.dirty());
  CHECK_FALSE(inner.dirty());
  CHECK_FALSE(leaf.dirty());
  CHECK(hidden.rect().empty());

  outer.reset_transient();
  REQUIRE(leaf.dirty());
  CHECK(inner.dirty());
  CHECK(outer.dirty());
  if (outer.dirty()) outer.draw(screen);
  CHECK(screen.text_at(0, 0) == "a");
  outer.draw(screen);
  outer.reset_transient();
  CHECK_FALSE(outer.dirty());
  CHECK_FALSE(inner.dirty());
  CHECK_FALSE(leaf.dirty());
}

TEST_CASE("First hidden placement retires an independently drawn leaf",
          "[scrollview][review-leaf-adoption]") {
  FeedbackLeaf leaf;
  ScrollView inner, outer;
  Screen independent{1, 1}, screen{1, 1};
  constexpr Rect viewport{0, 0, 1, 1};
  leaf.set_geometry(viewport);
  leaf.draw(independent);
  REQUIRE(independent.text_at(0, 0) == ".");
  REQUIRE(leaf.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(leaf.on_event(pointer(0, 0, MouseAction::Release)));
  REQUIRE(leaf.feedback);
  REQUIRE(leaf.rect() == viewport);

  REQUIRE(one(inner, leaf, {0, 1, 1, 1}));
  REQUIRE(one(outer, inner, viewport));
  outer.set_geometry(viewport);
  REQUIRE(inner.offset() == 0);
  outer.draw(screen);
  CHECK(leaf.rect().empty());
  CHECK_FALSE(leaf.feedback);
  CHECK(leaf.resets == 1);
  CHECK(leaf.draws == 1);
  CHECK(screen.text_at(0, 0).empty());
  CHECK_FALSE(outer.hit_test_tree(0, 0));

  REQUIRE(inner.set_offset(1));
  outer.draw(screen);
  CHECK(screen.text_at(0, 0) == ".");
  CHECK(leaf.resets == 1);
  CHECK(leaf.draws == 2);
  CHECK(leaf.rect() == viewport);
  REQUIRE(outer.hit_test_tree(0, 0));
  CHECK_FALSE(outer.on_event(pointer(0, 0, MouseAction::Release)));
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Release)));
  CHECK(leaf.presses == 2);
  CHECK(leaf.releases == 2);
}

TEST_CASE("A leaf's first direct placement settles prior geometry",
          "[scrollview][review-leaf-adoption]") {
  constexpr Rect viewport{0, 0, 1, 1};
  constexpr Rect hidden{0, 1, 1, 1};
  for (const bool placed : {false, true}) {
    for (const bool first_hidden : {false, true}) {
      DYNAMIC_SECTION((placed ? "independently placed" : "fresh")
                      << ", " << (first_hidden ? "hidden" : "visible")) {
        FeedbackLeaf leaf;
        ScrollView view;
        Screen independent{1, 1}, screen{1, 1};
        if (placed) {
          leaf.set_geometry(viewport);
          leaf.draw(independent);
          REQUIRE(independent.text_at(0, 0) == ".");
          REQUIRE(leaf.on_event(pointer(0, 0, MouseAction::Press)));
          REQUIRE(leaf.on_event(pointer(0, 0, MouseAction::Release)));
          REQUIRE(leaf.feedback);
        }
        view.set_geometry(viewport);
        REQUIRE(one(view, leaf, hidden));
        REQUIRE(leaf.rect().empty());
        REQUIRE(one(view, leaf, hidden));
        REQUIRE_FALSE(one(view, leaf, {0, -1, 1, 1}));
        CHECK(leaf.resets == 0);
        CHECK_FALSE(view.hit_test_tree(0, 0));

        const int resets = placed && first_hidden ? 1 : 0;
        if (first_hidden) {
          for (int frame = 0; frame < 2; ++frame) {
            view.draw(screen);
            CHECK(screen.text_at(0, 0).empty());
            CHECK(leaf.rect().empty());
            CHECK(leaf.draws == static_cast<int>(placed));
            CHECK(leaf.resets == resets);
            CHECK_FALSE(leaf.feedback);
            CHECK_FALSE(view.hit_test_tree(0, 0));
            CHECK_FALSE(view.dirty());
          }
        }

        REQUIRE(view.set_offset(1));
        for (int frame = 0; frame < 2; ++frame) {
          view.draw(screen);
          CHECK(screen.text_at(0, 0) == (placed && !first_hidden ? "!" : "."));
          CHECK(leaf.rect() == viewport);
          CHECK(leaf.resets == resets);
          CHECK(leaf.draws == static_cast<int>(placed) + frame + 1);
          CHECK(view.hit_test_tree(0, 0));
          CHECK_FALSE(view.capturing());
          CHECK_FALSE(view.dirty());
        }
      }
    }
  }
}

TEST_CASE("Late leaf attachment settles through an already hidden ancestor",
          "[scrollview][review-leaf-adoption]") {
  FeedbackLeaf leaf;
  Probe sibling;
  ScrollView inner, branch, outer;
  Screen independent{1, 1}, screen{3, 1};
  constexpr Rect viewport{0, 0, 1, 1};
  constexpr Rect sibling_slot{0, 0, 1, 2};
  constexpr Rect branch_slot{1, 1, 1, 1};
  sibling.paint = [](Screen& target, Rect) {
    target.write_text(0, 0, "S", kFg, kBg);
  };
  const std::array items{ScrollViewItem{&sibling, sibling_slot},
                         ScrollViewItem{&branch, branch_slot}};
  const std::array invalid{items[0], ScrollViewItem{nullptr, branch_slot}};
  outer.set_geometry({0, 0, 3, 1});
  REQUIRE(one(branch, inner, viewport));
  REQUIRE(outer.set_items(items));
  outer.draw(screen);
  REQUIRE(branch.rect().empty());
  REQUIRE_FALSE(outer.hit_test_tree(1, 0));
  outer.set_focused(true);
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(outer.on_event(pointer(0, 0, MouseAction::Release)));
  REQUIRE(sibling.focused());

  leaf.set_geometry(viewport);
  leaf.draw(independent);
  REQUIRE(independent.text_at(0, 0) == ".");
  REQUIRE(leaf.on_event(pointer(0, 0, MouseAction::Press)));
  REQUIRE(leaf.on_event(pointer(0, 0, MouseAction::Release)));
  REQUIRE(leaf.feedback);
  REQUIRE(one(inner, leaf, viewport));
  REQUIRE(one(inner, leaf, viewport));
  REQUIRE_FALSE(outer.set_items(invalid));
  REQUIRE(outer.set_items(items));
  CHECK(leaf.resets == 0);
  CHECK(leaf.rect().empty());
  CHECK_FALSE(outer.hit_test_tree(1, 0));

  ScrollView* route = &outer;
  Screen* revealed = &screen;
  int x = 1;
  int resets = 1;
  SECTION("The next draw still hides the branch") {
    for (int frame = 0; frame < 2; ++frame) {
      outer.draw(screen);
      CHECK(screen.text_at(0, 0) == "S");
      CHECK(screen.text_at(1, 0).empty());
      CHECK(leaf.rect().empty());
      CHECK(leaf.draws == 1);
      CHECK(leaf.resets == 1);
      CHECK_FALSE(leaf.feedback);
      CHECK_FALSE(outer.hit_test_tree(1, 0));
      CHECK_FALSE(outer.dirty());
    }
    REQUIRE(outer.set_offset(1));
  }
  SECTION("The next draw reveals the branch") {
    resets = 0;
    REQUIRE(outer.set_offset(1));
  }
  SECTION("The branch is removed before the leaf's first placement") {
    REQUIRE(one(outer, sibling, sibling_slot));
    REQUIRE(one(outer, sibling, sibling_slot));
    CHECK_FALSE(leaf.feedback);
    CHECK(leaf.resets == 1);
    CHECK(leaf.draws == 1);
    CHECK(leaf.rect().empty());
    outer.draw(screen);
    branch.set_geometry(viewport);
    route = &branch;
    revealed = &independent;
    x = 0;
  }

  route->draw(*revealed);
  CHECK(revealed->text_at(x, 0) == (resets == 0 ? "!" : "."));
  CHECK(leaf.resets == resets);
  CHECK(leaf.draws == 2);
  CHECK_FALSE(route->dirty());
  CHECK(screen.text_at(0, 0) == "S");
  CHECK(sibling.focused());
  CHECK(sibling.resets == 0);
  CHECK(sibling.events == 2);
  REQUIRE(route->hit_test_tree(x, 0));
  CHECK_FALSE(route->on_event(pointer(x, 0, MouseAction::Release)));
  REQUIRE(route->on_event(pointer(x, 0, MouseAction::Press)));
  REQUIRE(route->on_event(pointer(x, 0, MouseAction::Release)));
  CHECK(leaf.presses == 2);
  CHECK(leaf.releases == 2);
}

namespace {

// Exercise the same Input -> App::on_event -> route_mouse path as an app
// with one top-level ScrollView. Feed one complete SGR report at a time.
class ScrollMouseApp final : public App {
 public:
  ScrollView view;
  Widget* underneath{nullptr};
  Widget* root{&view};
  MouseEvent last_mouse;

  auto send_mouse(std::string_view report) -> bool {
    const int before = m_mouse_events;
    test_pump({report});
    REQUIRE(m_mouse_events == before + 1);
    return m_handled;
  }

  auto route(const MouseEvent& mouse) -> bool {
    return route_mouse(mouse, {underneath, root});
  }

  auto on_render(Screen& screen) -> void override { root->draw(screen); }

  auto on_event(const Event& event) -> void override {
    if (const auto* mouse = std::get_if<MouseEvent>(&event)) {
      ++m_mouse_events;
      last_mouse = *mouse;
      m_handled = route(*mouse);
    }
  }

 private:
  int m_mouse_events{0};
  bool m_handled{false};
};

class ScrollGapDialog final : public Dialog {
 public:
  ScrollGapDialog(ScrollView& view, Widget& underneath)
      : m_view(view), m_underneath(underneath) {
    add_child(&m_underneath, false);
    add_child(&m_view, false);
  }

 protected:
  auto content_cols() const -> int override { return 1; }
  auto content_rows() const -> int override { return 1; }
  auto layout_content(Rect area) -> void override {
    m_underneath.set_geometry(area);
    m_view.set_geometry(area);
  }
  auto draw_content(Screen& screen) -> void override {
    m_underneath.draw(screen);
    m_view.draw(screen);
  }

 private:
  ScrollView& m_view;
  Widget& m_underneath;
};

// The view is at zero-based screen (1,1), or SGR (2,2).
constexpr std::string_view kWheelDown = "\x1b[<65;2;2M";
constexpr std::string_view kWheelUp = "\x1b[<64;2;2M";
constexpr std::string_view kPress = "\x1b[<0;2;2M";
constexpr std::string_view kRelease = "\x1b[<0;2;2m";

} // namespace

TEST_CASE("App wheel routing over a one-cell ScrollView gap",
          "[scrollview][review-sparse-wheel]") {
  Probe child;
  ScrollMouseApp app;
  auto& view = app.view;
  Screen screen{2, 2};
  constexpr Rect viewport{1, 1, 1, 1};
  child.paint = [](Screen& target, Rect r) {
    target.write_text(r.x, r.y, "X", kFg, kBg);
  };
  view.set_geometry(viewport);
  REQUIRE(one(view, child, {0, 3, 1, 1}));
  app.on_render(screen);
  REQUIRE(view.viewport_rect() == viewport);
  REQUIRE(view.offset() == 0);
  REQUIRE(child.rect().empty());
  REQUIRE(child.draws == 0);
  REQUIRE(child.events == 0);
  REQUIRE(screen.text_at(1, 1).empty());

  SECTION("Empty click and wheel outside the parent") {
    app.send_mouse(kPress);
    app.send_mouse(kRelease);
    CHECK_FALSE(app.send_mouse("\x1b[<65;1;2M"));
    CHECK(view.offset() == 0);
    CHECK_FALSE(view.capturing());
    CHECK(child.events == 0);
    return;
  }

  SECTION("Positive control over a visible child with room to scroll") {
    REQUIRE(view.set_offset(3));
    app.on_render(screen);
    REQUIRE(view.hit_test_tree(1, 1));
    REQUIRE(screen.text_at(1, 1) == "X");
    child.accept = false;
    REQUIRE(app.send_mouse(kWheelUp));
    REQUIRE(view.offset() == 0);
    REQUIRE(child.events == 1);
    CHECK(child.pointer.scroll_up);
    CHECK(child.pointer.x == 0);
    CHECK(child.pointer.y == 0);
    // This point used to be a child hit. Clicks before redraw stay inert.
    CHECK_FALSE(view.hit_test_tree(1, 1));
    app.send_mouse(kPress);
    app.send_mouse(kRelease);
    CHECK(child.events == 1);
    app.on_render(screen);
    CHECK(screen.text_at(1, 1).empty());
    CHECK(child.rect().empty());
    return;
  }

  constexpr MouseEvent down{.x = 1, .y = 1, .button = -1, .scroll_down = true};
  SECTION("Direct delivery control") {
    REQUIRE(view.on_event(down));
  }
  SECTION("Proposed delivery through App over the empty cell") {
    CHECK(app.send_mouse(kWheelDown));
    CHECK(app.last_mouse.action() == MouseAction::Wheel);
    CHECK(app.last_mouse.button == down.button);
    CHECK(app.last_mouse.scroll_down);
    CHECK(app.last_mouse.x == down.x);
    CHECK(app.last_mouse.y == down.y);
  }

  REQUIRE(view.offset() == 3);
  CHECK(view.dirty());
  CHECK(view.viewport_rect().empty());
  CHECK(child.rect().empty());
  CHECK(child.events == 0);
  CHECK(child.draws == 0);
  CHECK(screen.text_at(1, 1).empty());

  app.on_render(screen);
  REQUIRE(view.viewport_rect() == viewport);
  REQUIRE(screen.text_at(1, 1) == "X");
  REQUIRE(child.draws == 1);
  REQUIRE(view.hit_test_tree(1, 1));
  REQUIRE(app.send_mouse(kPress));
  CHECK(child.events == 1);
  CHECK(child.pointer.action() == MouseAction::Press);
  CHECK(child.pointer.x == 0);
  CHECK(child.pointer.y == 0);
  CHECK(view.capturing());
}

TEST_CASE("Proposed App wheel delivery stays inside the clipped ScrollView",
          "[scrollview][review-sparse-wheel]") {
  Probe child;
  child.escape_hit = true;
  ScrollMouseApp app;
  auto& view = app.view;
  Screen screen{2, 2};
  view.set_geometry({1, 1, 2, 1});
  REQUIRE(one(view, child, {0, 3, 2, 1}));
  app.on_render(screen);
  REQUIRE(view.viewport_rect() == Rect{1, 1, 1, 1});
  REQUIRE(view.offset() == 0);
  REQUIRE(child.rect().empty());
  REQUIRE(child.draws == 0);

  // (2,1) is inside the logical parent but outside the physical clip.
  CHECK_FALSE(app.send_mouse("\x1b[<65;3;2M"));
  REQUIRE(view.offset() == 0);
  CHECK(app.send_mouse(kWheelDown));
  REQUIRE(view.offset() == 3);
  CHECK(child.events == 0);
  app.on_render(screen);
  CHECK(child.draws == 1);
  CHECK(view.hit_test_tree(1, 1));
  CHECK_FALSE(view.hit_test_tree(2, 1));
  app.send_mouse("\x1b[<0;3;2M");
  CHECK(child.events == 0);
}

TEST_CASE("App wheel honors child priority and covers a clipped ScrollView gap",
          "[scrollview][review-sparse-wheel]") {
  Probe child, underneath;
  ScrollMouseApp app;
  app.underneath = &underneath;
  underneath.set_geometry({0, 0, 3, 2});
  Screen screen{2, 2};
  auto& view = app.view;
  view.set_geometry({1, 1, 2, 1});
  REQUIRE(one(view, child, {0, 3, 2, 1}));
  app.on_render(screen);
  REQUIRE(view.viewport_rect() == Rect{1, 1, 1, 1});

  // The clipped-away part reaches the sibling. So does an empty-cell click.
  REQUIRE(app.send_mouse("\x1b[<65;3;2M"));
  CHECK(underneath.events == 1);
  REQUIRE(app.send_mouse(kPress));
  CHECK(underneath.events == 2);
  CHECK_FALSE(view.capturing());

  REQUIRE(app.send_mouse(kWheelUp));
  CHECK(view.offset() == 0);
  REQUIRE(app.send_mouse(kWheelDown));
  REQUIRE(view.offset() == 3);
  CHECK(underneath.events == 2);
  CHECK(child.events == 0);

  app.on_render(screen);
  REQUIRE(app.send_mouse(kWheelUp));
  CHECK(view.offset() == 3);
  REQUIRE(child.events == 1);
  CHECK(child.pointer.scroll_up);
  CHECK(child.pointer.x == 0);
  CHECK(child.pointer.y == 0);

  child.accept = false;
  REQUIRE(app.send_mouse(kWheelDown));
  CHECK(view.offset() == 3);
  REQUIRE(app.send_mouse(kWheelUp));
  CHECK(view.offset() == 0);
  CHECK(child.events == 3);
  CHECK(underneath.events == 2);
}

TEST_CASE("App wheel reaches a ScrollView gap in the active Notebook page",
          "[scrollview][review-wheel-contract]") {
  Probe child;
  ScrollMouseApp app;
  Notebook notebook;
  app.root = &notebook;
  Screen screen{1, 2};
  notebook.set_geometry({0, 0, 1, 2});
  REQUIRE(one(app.view, child, {0, 3, 1, 1}));
  REQUIRE(notebook.add_page("Page", &app.view));
  app.on_render(screen);
  REQUIRE(app.view.viewport_rect() == Rect{0, 1, 1, 1});
  REQUIRE_FALSE(app.view.hit_test(0, 1));

  CHECK(app.send_mouse("\x1b[<65;1;2M"));
  CHECK(app.view.offset() == 3);
  CHECK(child.events == 0);
}

TEST_CASE("App wheel reaches a ScrollView gap inside an inline Dialog",
          "[scrollview][review-dialog-wheel]") {
  Probe child, underneath;
  ScrollMouseApp app;
  ScrollGapDialog dialog{app.view, underneath};
  app.root = &dialog;
  Screen screen{3, 3};
  REQUIRE(one(app.view, child, {0, 3, 1, 1}));
  app.on_render(screen);
  REQUIRE(app.view.viewport_rect() == Rect{1, 1, 1, 1});
  REQUIRE_FALSE(app.view.hit_test(1, 1));

  REQUIRE(app.send_mouse(kPress));
  CHECK(underneath.events == 1);
  REQUIRE(app.send_mouse(kWheelDown));
  CHECK(app.view.offset() == 3);
  CHECK(underneath.events == 1);
  CHECK(child.events == 0);
}

TEST_CASE("Malformed wheel cannot claim an empty ScrollView cell",
          "[scrollview][review-wheel-contract]") {
  Probe child;
  ScrollMouseApp app;
  Screen screen{2, 2};
  app.view.set_geometry({1, 1, 1, 1});
  REQUIRE(one(app.view, child, {0, 3, 1, 1}));
  app.on_render(screen);

  MouseEvent mouse{.x = 1, .y = 1, .button = -1, .scroll_down = true};
  SECTION("Press bit") {
    mouse.pressed = true;
  }
  SECTION("Motion bit") {
    mouse.motion = true;
  }
  CHECK_FALSE(app.route(mouse));
  CHECK(app.view.offset() == 0);
  CHECK(child.events == 0);
}

TEST_CASE("A nested ScrollView gets wheel over its visible gap first",
          "[scrollview][review-sparse-wheel]") {
  Probe child, offscreen;
  ScrollView inner, outer;
  Screen screen{1, 1};
  outer.set_geometry({0, 0, 1, 1});
  REQUIRE(one(inner, child, {0, 3, 1, 1}));
  REQUIRE(
      outer.set_items(std::array{ScrollViewItem{&inner, {0, 0, 1, 1}},
                                 ScrollViewItem{&offscreen, {0, 6, 1, 1}}}));
  outer.draw(screen);
  CHECK_FALSE(outer.hit_test(0, 0));
  REQUIRE(outer.on_event(
      MouseEvent{.x = 0, .y = 0, .button = -1, .scroll_down = true}));
  CHECK(inner.offset() == 3);
  CHECK(outer.offset() == 0);
  CHECK(child.events == 0);
  CHECK(offscreen.events == 0);
}

TEST_CASE(
    "ScrollView preserves earlier Kitty upload credit through a refused crop",
    "[scrollview][pixels][opaque-credit]") {
  bool early = false;
  SECTION("Crop known at collection") {
    early = true;
  }
  SECTION("Crop known at submission") {
    early = false;
  }
  CAPTURE(early);

  using Credit = std::pair<Rect, std::uint64_t>;
  struct Producer final : Widget {
    EncodedImage png;
    std::vector<Credit> credits;
    bool content_dirty{true};
    int declarations{0};
    int borrows{0};

    auto draw(Screen& screen) -> void override {
      for (int x = 0; x < screen.cols(); ++x)
        screen.write_text(x, 0, "Q", kFg, kBg);
    }

    auto pixel_regions() -> std::vector<Rect> override {
      ++declarations;
      return {rect()};
    }

    auto pixel_region_state(Rect) const noexcept -> PixelRegionState override {
      return {PixelRegionMode::Persistent, content_dirty, 7};
    }

    auto draw_encoded_pixels(Rect) -> const EncodedImage* override {
      ++borrows;
      return &png;
    }

    auto pixel_region_submitted(Rect original, std::uint64_t revision) noexcept
        -> void override {
      credits.emplace_back(original, revision);
      if (revision == 7) content_dirty = false;
    }

    auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
        -> void override {
      pixel_region_submitted(region, revision);
    }
  };

  struct CreditApp final : App, ByteSink {
    Producer producer;
    ScrollView view;
    bool early{false};
    bool capture{true};
    int renders{0};
    int writes{0};
    std::size_t credits_at_write{0};
    std::string wire;
    std::string incoming;

    auto run(std::unique_ptr<TerminalDriver> selected) -> void {
      std::string unused;
      set_frame_ms(0);
      test_run_frames(2, 4, 2, &unused, std::move(selected));
    }

    auto on_render(Screen& screen) -> void override {
      driver().set_output(this);
      const bool shrink = ++renders == 2;
      REQUIRE(incoming.empty());
      screen.clear();
      if (shrink && early) screen.resize(2, 2);
      view.draw(screen);
      REQUIRE(view.viewport_rect() == Rect{1, 0, shrink && early ? 1 : 2, 1});
      REQUIRE(producer.rect() == Rect{0, 0, 2, 1});
      render_pixel_regions(view);
      if (shrink && !early) {
        // The full declaration went through collection before the clip changed.
        CHECK(screen.text_at(2, 0).empty());
        screen.resize(2, 2);
      }
      if (shrink) screen.write_text(0, 1, "M", kFg, kBg);
    }

    auto read_available(char* out, int max) -> int override {
      const auto count =
          std::min(incoming.size(), static_cast<std::size_t>(max));
      incoming.copy(out, count);
      incoming.erase(0, count);
      return static_cast<int>(count);
    }

    auto write(std::span<const char> bytes)
        -> std::expected<void, ErrorEvent> override {
      if (!capture) return {};
      ++writes;
      wire.assign(bytes.begin(), bytes.end());
      credits_at_write = producer.credits.size();
      if (renders == 2)
        return std::unexpected(
            ErrorEvent{Severity::Warning, "sink", "refused"});
      return {};
    }
  };

  // Valid 100 by 70 grayscale PNG from the delayed-OK fixture in pixels.cpp.
  constexpr std::array<unsigned char, 78> png{
      0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
      0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x46,
      0x01, 0x00, 0x00, 0x00, 0x00, 0x12, 0xfd, 0x0c, 0xc4, 0x00, 0x00, 0x00,
      0x15, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0x8f, 0x0c, 0x18,
      0x46, 0x79, 0xa3, 0xbc, 0x51, 0xde, 0x10, 0xe7, 0x01, 0x00, 0x67, 0xb1,
      0x8a, 0xa0, 0xd8, 0xaf, 0x23, 0x82, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
      0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
  };
  constexpr Rect original{0, 0, 2, 1};
  const auto payload = std::as_bytes(std::span{png});
  CreditApp app;
  app.early = early;
  app.producer.png = {ImageFormat::Png, payload, {100, 70}};
  app.view.set_geometry({1, 0, 2, 1});
  REQUIRE(one(app.view, app.producer, original));

  auto selected = std::make_unique<KittyDriver>();
  auto& kitty = *selected;
  kitty.set_placement_mode(KittyDriver::PlacementMode::UnicodePlaceholders);
  REQUIRE(kitty.supports_image_placement({}));
  ImagePlacementOptions cropped;
  cropped.source = PixelRect{0, 0, 50, 70};
  REQUIRE_FALSE(kitty.supports_image_placement(cropped));

  int observations = 0;
  std::uint32_t id = 0;
  tfsupport::TerminalGrid accepted_grid(4, 2);
  app.set_frame_observer([&](const FrameObservation& observed) {
    ++observations;
    REQUIRE(observations == app.writes);
    CAPTURE(observations, app.wire);
    REQUIRE(observed.bytes.total() == app.wire.size());
    REQUIRE(app.wire.find("\xF4\x8E\xBB\xAE") == std::string::npos);
    const auto commands = tfsupport::apcs(app.wire);
    const ImageResidency resident{0, 1, payload.size()};
    if (observations == 1) {
      REQUIRE(observed.output_accepted);
      REQUIRE(commands.size() == 1);
      REQUIRE(tfsupport::key_value(commands.front(), "a") == "t");
      REQUIRE(tfsupport::key_value(commands.front(), "f") == "100");
      REQUIRE(tfsupport::key_value(commands.front(), "q") == "0");
      REQUIRE(tfsupport::reassemble(app.wire) ==
              std::vector<std::byte>(payload.begin(), payload.end()));
      const auto ids = tfsupport::ids_named(app.wire);
      REQUIRE(ids.size() == 1);
      id = *ids.begin();
      REQUIRE(id != 0);
      REQUIRE(kitty.residency() == resident);
      REQUIRE(app.producer.credits.empty());
      accepted_grid.feed(app.wire);
      app.incoming = "\033_Gi=" + std::to_string(id) + ";OK\033\\";
      return;
    }

    REQUIRE(observations == 2);
    app.capture = false; // Discard the seam's subsequent shutdown write.
    REQUIRE_FALSE(observed.output_accepted);
    auto attempted_grid = accepted_grid;
    attempted_grid.feed(app.wire);
    REQUIRE(attempted_grid.at(0, 1).text == "M");

    CHECK(tfsupport::transmit_chunks(commands).empty());
    CHECK(tfsupport::placements(app.wire).empty());
    const auto root_deletes = tfsupport::data_deletes_of(app.wire, id);
    const auto placement_deletes =
        tfsupport::placement_deletes_of(app.wire, id);
    CAPTURE(id, root_deletes, placement_deletes);
    CHECK(tfsupport::cmds_of(app.wire, "d", "", id) == 0);
    CHECK(kitty.residency() == resident);
    CHECK(app.producer.credits == std::vector<Credit>{{original, 7}});
    CHECK(app.credits_at_write == app.producer.credits.size());
  });
  app.run(std::move(selected));
  CHECK(observations == 2);
  CHECK(app.producer.declarations == 2);
  CHECK(app.producer.borrows == 1);
}

TEST_CASE(
    "ScrollView preserves a PixelSurface edit across a delayed indirect OK",
    "[scrollview][pixels][indirect-stale]") {
  bool edit = true;
  bool refuse_crop_write = false;
  SECTION("Accept the crop after editing A to B") {
  }
  SECTION("Accept the crop with A unchanged") {
    edit = false;
  }
  SECTION("Refuse the crop after editing A to B") {
    refuse_crop_write = true;
  }
  CAPTURE(edit, refuse_crop_write);

  using Payload = std::vector<std::byte>;
  struct Lease final : ImageTransferLease {
    std::string name;
    int& retired;

    Lease(std::string locator, int& released)
        : name(std::move(locator)), retired(released) {}
    ~Lease() override { ++retired; }

    auto medium() const noexcept -> ImageTransferMedium override {
      return ImageTransferMedium::SharedMemory;
    }
    auto locator() const noexcept -> std::string_view override { return name; }
  };
  struct Transport final : ImageTransport {
    std::map<std::string, Payload> staged;
    int retired{0};

    auto stage(std::span<const std::byte> payload)
        -> std::expected<std::unique_ptr<ImageTransferLease>,
                         ErrorEvent> override {
      auto locator =
          "/termforge-test-image-" + std::to_string(staged.size() + 1);
      staged.emplace(locator, Payload{payload.begin(), payload.end()});
      return std::make_unique<Lease>(std::move(locator), retired);
    }
  };

  struct TestApp final : App, ByteSink {
    PixelSurface surface;
    ScrollView view;
    bool refuse_crop_write{false};
    bool capture{true};
    int renders{0};
    int writes{0};
    bool dirty_at_write{false};
    std::uint64_t credits_at_write{0};
    std::string incoming;
    std::string wire;

    explicit TestApp(Pixel fill) : surface(Extent{2, 1}, fill) {}

    auto run(std::unique_ptr<TerminalDriver> selected) -> void {
      std::string unused;
      set_frame_ms(0);
      test_run_frames(4, 4, 2, &unused, std::move(selected));
    }

    auto on_render(Screen& screen) -> void override {
      driver().set_output(this);
      const bool crop = ++renders == 2;
      REQUIRE(incoming.empty());
      const int cols = crop ? 2 : 4;
      if (screen.cols() != cols) screen.resize(cols, 2);
      screen.clear();
      view.draw(screen);
      REQUIRE(view.viewport_rect() == Rect{1, 0, crop ? 1 : 2, 1});
      REQUIRE(surface.rect() == Rect{0, 0, 2, 1});
      render_pixel_regions(view);
      if (crop) screen.write_text(0, 1, "M", kFg, kBg);
    }

    auto read_available(char* out, int max) -> int override {
      const auto count =
          std::min(incoming.size(), static_cast<std::size_t>(max));
      incoming.copy(out, count);
      incoming.erase(0, count);
      return static_cast<int>(count);
    }

    auto write(std::span<const char> bytes)
        -> std::expected<void, ErrorEvent> override {
      if (!capture) return {};
      ++writes;
      wire.assign(bytes.begin(), bytes.end());
      dirty_at_write = surface.content_dirty();
      credits_at_write = surface.submission_count();
      if (renders == 2 && refuse_crop_write)
        return std::unexpected(
            ErrorEvent{Severity::Warning, "sink", "refused"});
      return {};
    }
  };

  constexpr Pixel a{255, 255, 255, 255};
  constexpr Pixel b{255, 0, 0, 255};
  const Payload initial(8, std::byte{0xff}); // Two opaque white RGBA pixels.
  auto expected = initial;
  if (edit)
    expected[1] = expected[2] = std::byte{0}; // First pixel becomes red.

  auto transport = std::make_shared<Transport>();
  TestApp app(a);
  app.refuse_crop_write = refuse_crop_write;
  app.view.set_geometry({1, 0, 2, 1});
  REQUIRE(one(app.view, app.surface, {0, 0, 2, 1}));

  auto selected = std::make_unique<KittyDriver>();
  selected->set_image_transport(transport);
  selected->set_placement_mode(KittyDriver::PlacementMode::UnicodePlaceholders);
  REQUIRE(selected->supports_image_placement({}));
  ImagePlacementOptions cropped;
  cropped.source = PixelRect{0, 0, 1, 1};
  REQUIRE_FALSE(selected->supports_image_placement(cropped));

  struct Root {
    Payload payload;
    bool placed{false};
  };
  std::map<std::string, Root> accepted_roots;
  tfsupport::TerminalGrid accepted_grid(4, 2);
  constexpr std::string_view placeholder = "\xF4\x8E\xBB\xAE";
  std::string first_id;
  bool saw_placement = false;
  int frame = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    ++frame;
    REQUIRE(frame == app.writes);
    if (frame == 4) app.capture = false; // Ignore the seam's shutdown write.
    CAPTURE(frame, first_id, app.wire, app.dirty_at_write, app.credits_at_write,
            transport->staged.size(), transport->retired);
    REQUIRE(observed.output_accepted == !(frame == 2 && refuse_crop_write));
    const auto commands = tfsupport::apcs(app.wire);
    if (frame == 1) {
      REQUIRE(commands.size() == 1);
      const auto& upload = commands.front();
      REQUIRE(tfsupport::key_value(upload, "a") == "t");
      REQUIRE(tfsupport::key_value(upload, "t") == "s");
      first_id = tfsupport::key_value(upload, "i");
      REQUIRE_FALSE(first_id.empty());
      REQUIRE(app.dirty_at_write);
      REQUIRE(app.credits_at_write == 0);
      REQUIRE(app.surface.submission_count() == 0);
      REQUIRE(transport->staged.size() == 1);
      REQUIRE(transport->staged.begin()->second == initial);
      CHECK(transport->retired == 0);
      CHECK(app.wire.find(placeholder) == std::string::npos);
      if (edit) app.surface.pixels().front() = b;
    } else if (frame == 2) {
      // Observe the attempted crop even if the sink refuses it.
      auto attempted = accepted_grid;
      attempted.feed(app.wire);
      CHECK(attempted.at(0, 1).text == "M");
      CHECK(attempted.at(1, 0).text == (edit ? ":" : "@"));
      CHECK(tfsupport::transmit_chunks(commands).empty());
      CHECK(tfsupport::placements(app.wire).empty());
      CHECK(app.wire.find(placeholder) == std::string::npos);
      CHECK(transport->retired == 1); // The earlier image-scoped OK resolved A.
      if (edit) CHECK(app.dirty_at_write);
    }
    if (!observed.output_accepted) return;

    // Follow only accepted commands in emission order. Two pixels fit in one
    // APC. An indirect APC carries a locator, so match it to a staged copy.
    std::string awaiting_ok;
    for (const auto& command : commands) {
      const auto key = [&](std::string_view name) {
        return tfsupport::key_value(command, name);
      };
      const auto action = key("a");
      const auto id = key("i");
      CAPTURE(action, id);
      if (action == "t" || action == "f") {
        REQUIRE_FALSE(id.empty());
        CHECK(key("f") == "32");
        CHECK(key("s") == "2");
        CHECK(key("v") == "1");
        auto payload = tfsupport::b64_decode(command.payload);
        if (key("t") == "s") {
          CHECK(action == "t");
          CHECK(key("q") == "0");
          REQUIRE_FALSE(payload.empty());
          const std::string locator{
              reinterpret_cast<const char*>(payload.data()), payload.size()};
          const auto staged = transport->staged.find(locator);
          REQUIRE(staged != transport->staged.end());
          payload = staged->second;
          REQUIRE(awaiting_ok.empty());
          awaiting_ok = id;
        } else {
          CHECK(key("t") == "d");
          CHECK(key("m") == "0");
        }
        if (action == "t") {
          accepted_roots[id] = Root{std::move(payload)};
        } else {
          CHECK(key("r") == "1");
          CHECK(key("X") == "1");
          const auto root = accepted_roots.find(id);
          CHECK(root != accepted_roots.end());
          if (root != accepted_roots.end())
            root->second.payload = std::move(payload);
        }
      } else if (action == "d" && key("d") == "I") {
        accepted_roots.erase(id);
      } else if (action == "d" && key("d") == "i") {
        const auto root = accepted_roots.find(id);
        if (root != accepted_roots.end()) root->second.placed = false;
      } else if (action == "p") {
        CHECK(frame >= 3);
        CHECK(key("U") == "1");
        CHECK(key("c") == "2");
        CHECK(key("r") == "1");
        CHECK(id != awaiting_ok);
        const auto root = accepted_roots.find(id);
        CHECK(root != accepted_roots.end());
        if (root != accepted_roots.end()) {
          CHECK(root->second.payload == expected);
          root->second.placed = true;
        }
      }
    }
    accepted_grid.feed(app.wire);
    if (app.wire.find(placeholder) != std::string::npos) {
      const auto& lead = accepted_grid.at(1, 0);
      const auto& tail = accepted_grid.at(2, 0);
      const auto id = std::to_string(lead.fg);
      CHECK(lead.placeholder());
      CHECK(tail.placeholder());
      CHECK(tail.fg == lead.fg);
      CHECK(id != awaiting_ok);
      const auto root = accepted_roots.find(id);
      CHECK(root != accepted_roots.end());
      if (root != accepted_roots.end()) {
        CHECK(root->second.placed);
        CHECK(root->second.payload == expected);
      }
      saw_placement = true;
    }
    if (!awaiting_ok.empty())
      app.incoming = "\033_Gi=" + awaiting_ok + ";OK\033\\";
  });

  app.run(std::move(selected));
  CHECK(frame == 4);
  CHECK(app.incoming.empty());
  CHECK(saw_placement);
}
