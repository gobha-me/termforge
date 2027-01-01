#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <limits>
#include <memory>
#include <new>
#include <utility>

#include "support/events.hpp"
#include "support/screen.hpp"
#include "support/terminal_grid.hpp"
#include "termforge/core/renderer.hpp"
#include "termforge/drivers/fallback_driver.hpp"
#include "termforge/widgets/tree_view.hpp"

using namespace termforge;

namespace termforge::detail {

struct TreeViewProbe {
  static auto drawn(const TreeView& tree) -> int { return tree.m_draw_visits; }
  static auto expanded(const TreeView& tree) -> int {
    return tree.m_expansion_visits;
  }
};

} // namespace termforge::detail

namespace {

thread_local std::size_t* allocation_count = nullptr;

auto allocate(std::size_t bytes) -> void* {
  if (allocation_count) ++*allocation_count;
  if (auto* ptr = std::malloc(bytes == 0 ? 1 : bytes)) return ptr;
  throw std::bad_alloc{};
}

struct CountAllocations {
  std::size_t count{0};
  CountAllocations() { allocation_count = &count; }
  ~CountAllocations() { allocation_count = nullptr; }
};

auto key(Key code) -> KeyEvent {
  return KeyEvent{.key = code};
}

auto click(int x, int y) -> MouseEvent {
  return MouseEvent{.x = x, .y = y, .button = 0, .pressed = true};
}

auto fixture() -> std::vector<TreeNodeDesc> {
  return {{11, 10, "child"},
          {10, kTreeRoot, "root"},
          {111, 11, "grandchild"},
          {12, 10, "sibling"},
          {20, kTreeRoot, "other"}};
}

auto roots(int count) -> std::vector<TreeNodeDesc> {
  std::vector<TreeNodeDesc> result;
  for (int i = 1; i <= count; ++i)
    result.push_back(
        {static_cast<TreeNodeId>(i), kTreeRoot, std::to_string(i)});
  return result;
}

} // namespace

void* operator new(std::size_t bytes) {
  return allocate(bytes);
}
void* operator new[](std::size_t bytes) {
  return allocate(bytes);
}
void operator delete(void* ptr) noexcept {
  std::free(ptr);
}
void operator delete[](void* ptr) noexcept {
  std::free(ptr);
}
void operator delete(void* ptr, std::size_t) noexcept {
  std::free(ptr);
}
void operator delete[](void* ptr, std::size_t) noexcept {
  std::free(ptr);
}

TEST_CASE("TreeView validation refuses atomically", "[treeview]") {
  TreeView tree;
  tree.set_geometry({0, 0, 20, 2});
  REQUIRE(tree.set_nodes(fixture()));
  REQUIRE(tree.set_selected(111));
  Screen before{20, 2};
  tree.draw(before);

  const auto refuse = [&](std::vector<TreeNodeDesc> invalid) {
    const auto result = tree.set_nodes(std::move(invalid));
    REQUIRE_FALSE(result);
    CHECK(result.error().severity == Severity::Warning);
    CHECK_FALSE(tree.dirty());
    CHECK(tree.selected() == 111);
    CHECK(tree.expanded(10));
    CHECK(tree.expanded(11));
    CHECK(tree.viewport() == ScrollbarViewport{5, 1, 2});
    CHECK(tree.row_of(111) == 2);
    CHECK(tree.label(111) == "grandchild");
    Screen after{20, 2};
    tree.draw(after);
    for (int y = 0; y < after.rows(); ++y)
      for (int x = 0; x < after.cols(); ++x)
        REQUIRE(std::as_const(after).at(x, y) ==
                std::as_const(before).at(x, y));
  };

  refuse({{0, 0, "reserved"}});
  refuse({{1, 0, "first"}, {1, 0, "duplicate"}});
  refuse({{1, 2, "orphan"}});
  refuse({{1, 2, "cycle"}, {2, 1, "cycle"}, {3, 0, "separate root"}});
  refuse({{1, 1, "self"}});
  refuse(std::vector<TreeNodeDesc>(TreeView::kMaxNodes + 1ULL));
  REQUIRE_FALSE(tree.set_label(999, "unknown"));
  CHECK_FALSE(tree.dirty());
}

TEST_CASE("TreeView maintains preorder rows and splices visible descendants",
          "[treeview]") {
  using Probe = detail::TreeViewProbe;
  constexpr int children = 10'000;
  constexpr int grandchildren = 9;
  std::vector<TreeNodeDesc> nodes{{1, 0, "Root"}, {2, 0, "Other root"}};
  for (int i = 0; i < children; ++i) {
    const auto id = static_cast<TreeNodeId>(i + 3);
    nodes.push_back({id, 1, "Child"});
    for (int j = 0; j < grandchildren; ++j)
      nodes.push_back(
          {static_cast<TreeNodeId>(3 + children + i * grandchildren + j), id,
           "Hidden"});
  }
  TreeView tree;
  tree.set_geometry({0, 0, 30, 5});
  REQUIRE(tree.set_nodes(std::move(nodes)));
  REQUIRE(tree.visible_row_count() == 2);
  REQUIRE(tree.set_expanded(1, true));
  CHECK(Probe::expanded(tree) == children);
  REQUIRE(tree.visible_row_count() == children + 2);
  REQUIRE(tree.row_of(2) == children + 1);
  REQUIRE(tree.node_at_row(children) == children + 2);
  CHECK_FALSE(tree.row_of(children + 3));

  tree.set_scroll_offset(5000);
  Screen screen{30, 5};
  std::size_t allocation_total;
  {
    CountAllocations allocations;
    tree.draw(screen);
    allocation_total = allocations.count;
  }
  CHECK(allocation_total == 0);
  CHECK(Probe::drawn(tree) == 5);
  for (int row = 0; row < 5; ++row)
    CHECK(tfsupport::row_text(screen, row).find("Child") != std::string::npos);

  REQUIRE(tree.set_expanded(3, true));
  CHECK(Probe::expanded(tree) == grandchildren);
  CHECK(tree.visible_row_count() == children + 2 + grandchildren);
  CHECK(tree.row_of(children + 3) == 2);
  CHECK(tree.row_of(2) == children + 1 + grandchildren);
  REQUIRE(tree.set_expanded(3, false));
  CHECK(Probe::expanded(tree) == 0);
  CHECK(tree.visible_row_count() == children + 2);
  CHECK_FALSE(tree.row_of(children + 3));

  REQUIRE(tree.set_expanded(1, false));
  REQUIRE(tree.set_expanded(3, true));
  CHECK(Probe::expanded(tree) == 0);
  CHECK(tree.visible_row_count() == 2);
  REQUIRE(tree.set_expanded(1, true));
  CHECK(Probe::expanded(tree) == children + grandchildren);
  CHECK(tree.visible_row_count() == children + 2 + grandchildren);
}

TEST_CASE("TreeView sanitizes and fits labels in the same painted hit spans",
          "[treeview]") {
  TreeView tree;
  tree.set_geometry({0, 0, 12, 2});
  tree.set_style(BorderStyle::Ascii);
  constexpr auto raw = "\x1b[31m界e\u0301\x1b[0m!";
  REQUIRE(tree.set_nodes({{1, 0, "branch"}, {2, 1, raw}, {3, 0, "other"}}));
  REQUIRE(tree.set_expanded(1, true));
  REQUIRE(tree.label(2) == "界e\u0301!");
  Screen screen{12, 2};
  tree.draw(screen);
  CHECK(tfsupport::row_text(screen, 1, 6, 4) == "界e\u0301!");
  CHECK(screen.text_at(7, 1) == tfsupport::kContinuation);
  REQUIRE(tree.on_event(click(7, 1)));
  CHECK(tree.selected() == 2);
  REQUIRE(tree.set_label(2, "\x1b]0;title\x07界\u0301\u0302xyz"));
  tree.set_geometry({0, 0, 9, 2});
  tree.draw(screen);
  CHECK(tree.label(2) == "界\u0301\u0302xyz");
  CHECK(screen.text_at(6, 1) == "界\u0301\u0302");
  CHECK(screen.text_at(7, 1) == tfsupport::kContinuation);
  CHECK(screen.text_at(8, 1) == "|");

  // Press where the expander is painted after shrinking, then where it was.
  tree.set_marker_enabled(false);
  tree.set_geometry({0, 0, 4, 2});
  tree.draw(screen);
  REQUIRE(screen.text_at(0, 0) == "-");
  REQUIRE(tree.on_event(click(0, 0)));
  CHECK_FALSE(tree.expanded(1));
  REQUIRE(tree.on_event(click(2, 0)));
  CHECK_FALSE(tree.expanded(1));
}

TEST_CASE("TreeView clips deep indents, tiny viewports and offscreen geometry",
          "[treeview]") {
  TreeView tree;
  tree.set_style(BorderStyle::Ascii);
  tree.set_marker_enabled(false);
  Screen screen{28, 4};
  tree.set_geometry({0, 0, 28, 4});
  tree.draw(screen);
  CHECK_FALSE(tree.selected());
  CHECK(tfsupport::row_text(screen, 0) == std::string(28, ' '));
  REQUIRE(tree.set_nodes({{1, 0, "A", true}}));
  REQUIRE_FALSE(tree.set_expanded(1, true));
  tree.draw(screen);
  CHECK(screen.text_at(2, 0) == "A");

  std::vector<TreeNodeDesc> deep;
  for (TreeNodeId i = 1; i <= 10'000; ++i)
    deep.push_back({i, i - 1, "A"});
  REQUIRE(tree.set_nodes(std::move(deep)));
  tree.set_geometry({0, 0, 8, 2});
  REQUIRE(tree.set_selected(10'000));
  REQUIRE(tree.selected() == 10'000);
  CHECK(tree.visible_row_count() == 10'000);
  tree.draw(screen);
  CHECK(tfsupport::row_text(screen, 1, 0, 7).find('A') != std::string::npos);

  REQUIRE(tree.set_nodes(fixture()));
  REQUIRE(tree.set_selected(111));
  tree.set_geometry({0, 0, 28, 4});
  tree.set_scroll_offset(0);
  tree.draw(screen);
  CHECK(tfsupport::row_text(screen, 2, 0, 4) == "| `-");
  tree.set_indent(99);
  tree.draw(screen);
  CHECK(screen.text_at(18, 2) == "g");
  tree.set_indent(0);
  tree.draw(screen);
  CHECK(screen.text_at(4, 2) == "g");

  constexpr int max = std::numeric_limits<int>::max();
  constexpr int min = std::numeric_limits<int>::min();
  for (const Rect rect :
       {Rect{1, 1, 0, 0}, Rect{1, 1, 1, 1}, Rect{1, 1, 2, 1},
        Rect{-2, -1, 4, 2}, Rect{26, 3, max, max}, Rect{min, min, max, max}}) {
    Screen sentinels{28, 4};
    for (int y = 0; y < sentinels.rows(); ++y)
      sentinels.write_text(0, y, std::string(28, 'Z'), {}, {});
    tree.set_geometry(rect);
    tree.draw(sentinels);
    for (int y = 0; y < sentinels.rows(); ++y)
      for (int x = 0; x < sentinels.cols(); ++x)
        if (!rect.contains(x, y)) REQUIRE(sentinels.text_at(x, y) == "Z");
    CHECK_FALSE(tree.dirty());
  }
}

TEST_CASE("TreeView repairs selection silently and remembers surviving ids",
          "[treeview]") {
  TreeView tree;
  int notifications = 0;
  tree.on_select([&](TreeNodeId) { ++notifications; });
  tree.on_selection_change([&](TreeNodeId) { ++notifications; });
  tree.on_expanded_change([&](TreeNodeId, bool) { ++notifications; });
  tree.set_geometry({0, 0, 20, 2});
  REQUIRE(tree.set_nodes(fixture()));
  REQUIRE_FALSE(tree.set_selected(std::nullopt));
  REQUIRE_FALSE(tree.set_selected(0));
  REQUIRE(tree.set_selected(111));
  CHECK(tree.viewport() == ScrollbarViewport{5, 1, 2});
  REQUIRE(tree.set_expanded(10, false));
  CHECK(tree.selected() == 10);
  CHECK(tree.expanded(11));
  CHECK_FALSE(tree.row_of(111));

  REQUIRE(tree.set_selected(111));
  REQUIRE(tree.set_nodes({{20, 0, "other"},
                          {10, 0, "root"},
                          {11, 10, "new"},
                          {111, 11, "moved"},
                          {12, 10, "sibling"}}));
  CHECK(tree.selected() == 111);
  CHECK(tree.label(11) == "new");
  CHECK(tree.expanded(11));
  CHECK(tree.row_of(111) == 3);

  REQUIRE(tree.set_nodes({{20, 0, "other"},
                          {10, 0, "root"},
                          {11, 10, "parent"},
                          {12, 10, "sibling"}}));
  CHECK(tree.selected() == 11);
  CHECK_FALSE(tree.contains(111));

  REQUIRE(tree.set_nodes({{20, 0, "other"}, {10, 0, "temporarily a leaf"}}));
  CHECK(tree.selected() == 10);
  CHECK_FALSE(tree.expanded(10));
  REQUIRE(tree.set_nodes(
      {{20, 0, "other"}, {10, 0, "root"}, {11, 10, "restored branch"}}));
  CHECK(tree.expanded(10));
  REQUIRE(tree.set_selected(11));
  REQUIRE(tree.set_nodes(
      {{99, 0, "first"}, {10, 0, "root"}, {11, 10, "restored branch"}}));

  REQUIRE(tree.set_nodes(roots(4)));
  CHECK(tree.selected() == 3); // old row, now occupied by a different id
  CHECK_FALSE(tree.expanded(10));
  REQUIRE(tree.set_nodes({{100, 0, "last"}}));
  CHECK(tree.selected() ==
        100); // the previous row when the old row is past end
  tree.clear();
  CHECK_FALSE(tree.selected());
  CHECK(tree.viewport() == ScrollbarViewport{0, 0, 2});
  CHECK(tree.set_selected(std::nullopt));
  CHECK(notifications == 0);
}

TEST_CASE("TreeView keyboard navigation and activation", "[treeview]") {
  TreeView tree;
  tree.set_geometry({0, 0, 12, 2});
  REQUIRE(tree.set_nodes(fixture()));
  std::vector<TreeNodeId> changes;
  std::vector<std::pair<TreeNodeId, bool>> expansions;
  std::vector<TreeNodeId> activations;
  tree.on_selection_change([&](TreeNodeId id) { changes.push_back(id); });
  tree.on_expanded_change([&](TreeNodeId id, bool open) {
    CHECK(tree.expanded(id) == open);
    expansions.emplace_back(id, open);
  });
  tree.on_select([&](TreeNodeId id) { activations.push_back(id); });

  for (const auto code :
       {Key::Right, Key::Right, Key::Right, Key::Right, Key::Left, Key::Left,
        Key::Left, Key::Down, Key::Up, Key::PageDown, Key::End, Key::PageUp,
        Key::Home, Key::Enter})
    REQUIRE(tree.on_event(key(code)));
  REQUIRE(tree.on_event(KeyEvent{.key = Key::Char, .ch = U' '}));
  CHECK_FALSE(
      tree.on_event(KeyEvent{.key = Key::Down, .action = KeyAction::Release}));
  CHECK(tree.selected() == 10);
  CHECK(changes ==
        std::vector<TreeNodeId>{11, 111, 11, 10, 11, 10, 12, 20, 11, 10});
  CHECK(expansions == std::vector<std::pair<TreeNodeId, bool>>{
                          {10, true}, {11, true}, {11, false}, {10, false}});
  CHECK(activations == std::vector<TreeNodeId>{10});
}

TEST_CASE("TreeView mouse tracks row selection, expander and scroll column",
          "[treeview]") {
  TreeView tree;
  tree.set_style(BorderStyle::Ascii);
  tree.set_geometry({2, 1, 12, 4});
  auto nodes = roots(20);
  nodes.push_back({50, 1, "Child"});
  REQUIRE(tree.set_nodes(std::move(nodes)));
  int changes = 0;
  int expansions = 0;
  tree.on_selection_change([&](TreeNodeId) { ++changes; });
  tree.on_expanded_change([&](TreeNodeId, bool) { ++expansions; });
  Screen screen{15, 6};
  tree.draw(screen);
  REQUIRE(screen.text_at(4, 1) == "+");
  REQUIRE(screen.text_at(13, 1) == "#");
  REQUIRE(tree.on_event(click(4, 1)));
  CHECK(tree.expanded(1));
  CHECK(expansions == 1);
  REQUIRE(tree.on_event(click(5, 2)));
  CHECK(tree.selected() == 50);
  CHECK(changes == 1);

  REQUIRE(tree.on_event(click(13, 1))); // thumb
  CHECK(tree.viewport().offset == 0);
  REQUIRE(tree.on_event(click(13, 4))); // below thumb
  CHECK(tree.viewport().offset == 4);
  REQUIRE(tree.on_event(click(13, 1))); // above thumb
  CHECK(tree.viewport().offset == 0);
  REQUIRE(tree.on_event(
      MouseEvent{.x = 3, .y = 2, .button = -1, .scroll_down = true}));
  CHECK(tree.viewport().offset == 3);
  tree.draw(screen);
  CHECK(tree.viewport().offset == 3);
  CHECK(tree.selected() == 50);
  CHECK(changes == 1);
  CHECK_FALSE(tree.on_event(
      MouseEvent{.x = 3, .y = 2, .button = -1, .scroll_right = true}));
  CHECK_FALSE(tree.on_event(click(14, 2)));
  CHECK_FALSE(tree.on_event(
      MouseEvent{.x = 4, .y = 2, .pressed = true, .motion = true}));
}

TEST_CASE("TreeView callbacks can clear, replace or destroy their owner",
          "[treeview][lifetime]") {
  auto tree = std::make_unique<TreeView>();
  tree->set_geometry({0, 0, 20, 5});
  REQUIRE(tree->set_nodes(fixture()));
  int calls = 0;
  SECTION("activation clears content and its own slot") {
    tree->on_select([&](TreeNodeId id) {
      CHECK(id == 10);
      tree->clear();
      tree->on_select({});
      ++calls;
    });
    REQUIRE(tree->on_event(key(Key::Enter)));
    CHECK_FALSE(tree->selected());
  }
  SECTION("selection callback replaces storage and destroys the widget") {
    tree->on_selection_change([&](TreeNodeId id) {
      CHECK(id == 20);
      REQUIRE(tree->set_nodes({{999, 0, "replacement"}}));
      tree.reset();
      CHECK(id == 20);
      ++calls;
    });
    REQUIRE(tree->on_event(click(1, 1)));
    CHECK_FALSE(tree);
  }
  SECTION("expander callback destroys the widget during mouse dispatch") {
    tree->on_expanded_change([&](TreeNodeId id, bool open) {
      CHECK(id == 10);
      CHECK(open);
      tree.reset();
      ++calls;
    });
    REQUIRE(tree->on_event(click(2, 0)));
    CHECK_FALSE(tree);
  }
  CHECK(calls == 1);
}

TEST_CASE("TreeView preserves theme precedence and ASCII marker on fallback",
          "[treeview]") {
  TreeView tree;
  tree.set_geometry({0, 0, 20, 3});
  REQUIRE(tree.set_nodes(fixture()));
  REQUIRE(tree.set_expanded(10, true));
  Theme theme;
  theme.glyphs = BorderStyle::Ascii;
  theme.selection_fg = {1, 2, 3};
  theme.selection_bg = {4, 5, 6};
  theme.content_fg = {7, 8, 9};
  theme.content_bg = {11, 12, 13};
  theme.muted = {14, 15, 16};
  theme.accent = {17, 18, 19};
  tree.set_theme(theme);
  tree.set_focused(true);
  Screen screen{20, 3};
  tree.draw(screen);

  CHECK(screen.at(0, 0).fg == theme.selection_fg);
  CHECK(screen.at(0, 0).bg == theme.selection_bg);
  CHECK(screen.at(0, 0).attrs == Attr::Bold);
  CHECK(screen.at(0, 1).fg == theme.content_fg);
  CHECK(screen.at(0, 1).bg == theme.content_bg);
  CHECK(screen.at(19, 0).fg == theme.accent);
  CHECK(screen.at(19, 2).fg == theme.muted);
  CHECK(tfsupport::row_text(screen, 0, 0, 8) == "* - root");
  CHECK(tfsupport::row_text(screen, 1, 0, 5) == "  |-+");
  CHECK(tfsupport::row_text(screen, 2, 0, 4) == "  `-");

  FallbackDriver driver;
  std::string wire;
  driver.set_output(&wire);
  Renderer renderer{driver};
  renderer.present(screen);
  renderer.flush();
  CHECK(tfsupport::all_seven_bit(wire));
  tfsupport::TerminalGrid terminal{20, 3};
  terminal.feed(wire);
  CHECK(terminal.at(0, 0).text == "*");
  CHECK(terminal.at(0, 0).bg == terminal.at(0, 1).bg);
  CHECK(terminal.row_text(0).starts_with("* - root"));

  constexpr Rgb fg{70, 80, 90}, bg{40, 50, 60};
  tree.set_style(BorderStyle::Double);
  tree.set_colors(fg, bg);
  tree.set_selected_colors(bg, fg);
  tree.set_scrollbar_colors(fg, bg);
  tree.set_marker_enabled(false);
  tree.clear_theme();
  tree.set_theme(theme);
  tree.draw(screen);
  CHECK(screen.at(0, 0).fg == bg);
  CHECK(screen.at(0, 0).bg == fg);
  CHECK(screen.at(0, 1).fg == fg);
  CHECK(screen.at(0, 1).bg == bg);
  CHECK(screen.at(19, 0).fg == bg);
  CHECK(screen.at(19, 2).fg == fg);
  CHECK(screen.text_at(0, 0) == "▿");
  CHECK(screen.text_at(0, 1) == "╠");
}

TEST_CASE("TreeView viewport can round-trip through a standalone Scrollbar",
          "[treeview]") {
  TreeView tree;
  tree.set_geometry({0, 0, 12, 4});
  REQUIRE(tree.set_nodes(roots(20)));
  tree.set_scroll_offset(std::numeric_limits<int>::min());
  CHECK(tree.viewport() == ScrollbarViewport{20, 0, 4});

  Scrollbar bar;
  bar.set_geometry({12, 0, 1, 4});
  bar.on_change([&](int offset) { tree.set_scroll_offset(offset); });
  REQUIRE(bar.set_viewport(tree.viewport()));
  REQUIRE(bar.on_event(key(Key::PageDown)));
  CHECK(tree.viewport() == bar.viewport());
  CHECK(tree.viewport().offset == 4);
  CHECK(tree.selected() == 1);

  tree.set_scroll_offset(std::numeric_limits<int>::max());
  CHECK(tree.viewport() == ScrollbarViewport{20, 16, 4});
  tree.set_geometry({0, 0, 12, 19});
  CHECK(tree.viewport() == ScrollbarViewport{20, 1, 19});
  tree.set_geometry({0, 0, 0, -1});
  tree.set_scroll_offset(std::numeric_limits<int>::max());
  CHECK(tree.viewport() == ScrollbarViewport{20, 20, 0});
  REQUIRE(bar.set_viewport(tree.viewport()));
}
