#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "support/events.hpp"
#include "support/screen.hpp"
#include "support/terminal_grid.hpp"
#include "termforge/core/renderer.hpp"
#include "termforge/drivers/fallback_driver.hpp"
#include "termforge/widgets/tree_view.hpp"

using namespace termforge;
using namespace tfsupport;

namespace termforge::detail {
// Only the supplied operation counters are inspected; all other assertions
// observe public state, painted cells or events.
struct TreeViewProbe {
  static auto drawn(const TreeView& tree) -> int {
    return tree.m_last_draw_visits;
  }
  static auto expanded(const TreeView& tree) -> int {
    return tree.m_last_expand_visits;
  }
};
} // namespace termforge::detail

namespace tree_test {
auto draw_allocations(TreeView&, Screen&) -> std::size_t;
}

namespace {

auto forest() -> std::vector<TreeNodeDesc> {
  // Deliberately child-before-parent, with two roots and two nested branches.
  return {{21, 20, "leaf"}, {10, 0, "root"}, {30, 10, "sibling"},
          {20, 10, "branch"}, {40, 0, "other"}, {41, 40, "other child"}};
}

auto expect_rows(const TreeView& tree, const std::vector<TreeNodeId>& ids)
    -> void {
  REQUIRE(tree.visible_row_count() == static_cast<int>(ids.size()));
  CHECK_FALSE(tree.node_at_row(-1));
  CHECK_FALSE(tree.node_at_row(static_cast<int>(ids.size())));
  for (std::size_t i = 0; i < ids.size(); ++i) {
    INFO("visible row " << i);
    CHECK(tree.node_at_row(static_cast<int>(i)) == ids[i]);
    CHECK(tree.row_of(ids[i]) == static_cast<int>(i));
  }
}

auto roots(int count) -> std::vector<TreeNodeDesc> {
  std::vector<TreeNodeDesc> nodes;
  for (int i = 1; i <= count; ++i)
    nodes.push_back({static_cast<TreeNodeId>(i), 0, std::to_string(i)});
  return nodes;
}

struct Calls {
  std::vector<TreeNodeId> selections, activations;
  std::vector<std::pair<TreeNodeId, bool>> expansions;
  auto bind(TreeView& tree) -> void {
    tree.on_selection_change([this](TreeNodeId id) { selections.push_back(id); });
    tree.on_select([this](TreeNodeId id) { activations.push_back(id); });
    tree.on_expanded_change([this](TreeNodeId id, bool open) {
      expansions.emplace_back(id, open);
    });
  }
  auto empty() const -> bool {
    return selections.empty() && activations.empty() && expansions.empty();
  }
};

} // namespace

TEST_CASE("TreeView validates replacements without mutating the prior tree",
          "[treeview][failure]") {
  Calls calls;
  TreeView tree;
  calls.bind(tree);
  tree.set_geometry({1, 1, 20, 2});
  REQUIRE(tree.set_nodes(forest()));
  REQUIRE(tree.set_expanded(40, true));
  REQUIRE(tree.set_selected(21));
  tree.set_scroll_offset(2);
  const auto viewport = tree.viewport();
  Screen before{22, 4};
  tree.draw(before);
  REQUIRE_FALSE(tree.dirty());

  const auto unchanged = [&] {
    CHECK_FALSE(tree.dirty());
    CHECK(tree.selected() == 21);
    CHECK(tree.expanded(10));
    CHECK(tree.expanded(20));
    CHECK(tree.expanded(40));
    expect_rows(tree, {10, 30, 20, 21, 40, 41});
    CHECK(tree.viewport() == viewport);
    for (const auto& node : forest()) {
      CHECK(tree.contains(node.id));
      CHECK(tree.label(node.id) == node.label);
    }
    Screen after{22, 4};
    tree.draw(after);
    // All labels here fit inline: Cell equality is exact, not just text.
    for (int y = 0; y < after.rows(); ++y)
      for (int x = 0; x < after.cols(); ++x)
        CHECK(after.at(x, y) == before.at(x, y));
    CHECK(calls.empty());
  };
  for (auto invalid : std::vector<std::vector<TreeNodeDesc>>{
           {{0, 0, "zero"}},
           {{1, 0, "one"}, {1, 0, "duplicate"}},
           {{1, 99, "missing"}},
           {{8, 0, "valid root"}, {1, 2, "cycle"}, {2, 1, "cycle"}},
           {{1, 1, "self"}},
           {{1, 2, "cycle"}, {2, 3, "cycle"}, {3, 1, "cycle"}}}) {
    const auto result = tree.set_nodes(std::move(invalid));
    REQUIRE_FALSE(result);
    CHECK(result.error().severity == Severity::Warning);
    unchanged();
  }
  // Every descriptor is otherwise valid, so a missing cap check cannot pass
  // this test merely by rejecting duplicate/zero ids.
  std::vector<TreeNodeDesc> oversized(
      static_cast<std::size_t>(TreeView::kMaxNodes) + 1);
  TreeNodeId next = 1;
  for (auto& node : oversized) node.id = next++;
  const auto refused = tree.set_nodes(std::move(oversized));
  REQUIRE_FALSE(refused);
  CHECK(refused.error().severity == Severity::Warning);
  unchanged();

  const auto bad_label = tree.set_label(99, "unknown");
  REQUIRE_FALSE(bad_label);
  CHECK(bad_label.error().severity == Severity::Warning);
  CHECK_FALSE(tree.set_expanded(99, true));
  CHECK_FALSE(tree.set_expanded(21, true));
  CHECK_FALSE(tree.set_selected(99));
  CHECK_FALSE(tree.set_selected(std::nullopt));
  unchanged();
}

TEST_CASE("TreeView owns labels and preserves stable ids across replacement",
          "[treeview]") {
  Calls calls;
  TreeView tree;
  calls.bind(tree);
  tree.set_geometry({0, 0, 16, 2});
  auto input = forest();
  REQUIRE(tree.set_nodes(input));
  input.front().label = "modified elsewhere";
  input.clear();
  CHECK(tree.label(21) == "leaf");
  expect_rows(tree, {10, 40});
  CHECK(tree.selected() == 10);
  CHECK(tree.contains(21));
  CHECK_FALSE(tree.row_of(21));

  REQUIRE(tree.set_selected(21)); // opens both ancestors in one gesture
  expect_rows(tree, {10, 30, 20, 21, 40});
  CHECK(tree.selected() == 21);
  CHECK(tree.viewport() == ScrollbarViewport{5, 2, 2});
  REQUIRE(tree.set_expanded(40, true));

  // Keep expansion keyed by id, not by index, even if the parent and root
  // ordering changes. A retained selection follows its new ancestry.
  REQUIRE(tree.set_nodes({{40, 0, "new root"}, {41, 40, "new child"},
                          {10, 0, "root"}, {20, 40, "moved branch"},
                          {21, 20, "moved leaf"}, {30, 10, "sibling"}}));
  expect_rows(tree, {40, 41, 20, 21, 10, 30});
  CHECK(tree.expanded(10));
  CHECK(tree.expanded(20));
  CHECK(tree.expanded(40));
  CHECK(tree.selected() == 21);
  CHECK(tree.label(21) == "moved leaf");

  REQUIRE(tree.set_expanded(40, false));
  expect_rows(tree, {40, 10, 30});
  CHECK(tree.selected() == 40);
  CHECK(tree.expanded(20)); // hidden expansion state is retained
  REQUIRE(tree.set_expanded(40, true));
  expect_rows(tree, {40, 41, 20, 21, 10, 30});
  REQUIRE(tree.set_selected(21));
  REQUIRE(tree.set_nodes({{40, 0, "root"}, {20, 40, "branch"},
                          {10, 0, "other"}}));
  CHECK(tree.selected() == 20); // nearest surviving ancestor

  REQUIRE(tree.set_nodes({{101, 0, "replacement"}, {102, 101, "child"}}));
  expect_rows(tree, {101});
  CHECK(tree.selected() == 101);
  CHECK_FALSE(tree.contains(40));
  CHECK_FALSE(tree.expanded(101));
  REQUIRE(tree.set_nodes({{40, 0, "returning id"}, {20, 40, "child"}}));
  CHECK_FALSE(tree.expanded(40)); // removed ids forget their state
  CHECK(calls.empty());
}

TEST_CASE("TreeView empty, single, advertised-empty and full-width ids",
          "[treeview]") {
  Calls calls;
  TreeView tree;
  calls.bind(tree);
  tree.set_geometry({1, 1, 10, 3});
  Screen screen{12, 5};
  screen.write_text(1, 1, "stale text", {}, {});
  tree.draw(screen);
  CHECK(row_text(screen, 1, 1, 10) == "          ");
  CHECK_FALSE(tree.selected());
  expect_rows(tree, {});
  CHECK(tree.set_selected(std::nullopt));
  CHECK_FALSE(tree.on_event(key(Key::Enter)));

  constexpr auto large_id = std::numeric_limits<TreeNodeId>::max();
  REQUIRE(tree.set_nodes({{large_id, 0, "single", true}}));
  expect_rows(tree, {large_id});
  CHECK(tree.selected() == large_id);
  tree.draw(screen);
  CHECK(row_text(screen, 1, 1, 10).find("single") != std::string::npos);
  REQUIRE(tree.set_expanded(large_id, true));
  CHECK(tree.expanded(large_id));
  expect_rows(tree, {large_id}); // no lazy child rows in #423
  CHECK_FALSE(tree.scrollbar_visible());
  REQUIRE(tree.set_label(large_id, "X"));
  tree.draw(screen);
  CHECK(row_text(screen, 1, 1, 10).find("single") == std::string::npos);
  CHECK(row_text(screen, 1, 1, 10).find('X') != std::string::npos);
  tree.clear();
  tree.draw(screen);
  CHECK(row_text(screen, 1, 1, 10) == "          ");
  CHECK_FALSE(tree.contains(large_id));
  CHECK_FALSE(tree.label(large_id));
  CHECK_FALSE(tree.selected());
  CHECK(tree.viewport() == ScrollbarViewport{0, 0, 3});
  CHECK(calls.empty());
}

TEST_CASE("TreeView Unicode fitting and painted columns agree with mouse hits",
          "[treeview][mouse]") {
  TreeView tree;
  tree.set_geometry({2, 1, 9, 3});
  tree.set_style(BorderStyle::Ascii);
  REQUIRE(tree.set_nodes({{1, 0, "A\033[31m界e\u0301Z!"},
                          {2, 1, "子"}}));
  CHECK(tree.label(1) == "A界e\u0301Z!");
  Screen screen{14, 6};
  tree.draw(screen);
  // Six content columns after the marker gutter, five after the expander.
  CHECK(screen.text_at(4, 1) == "+");
  CHECK(screen.text_at(5, 1) == "A");
  CHECK(screen.text_at(6, 1) == "界");
  CHECK(screen.text_at(7, 1) == kContinuation);
  CHECK(screen.text_at(8, 1) == "e\u0301");
  CHECK(screen.text_at(9, 1) == "Z");
  CHECK(screen.text_at(10, 1).empty()); // reserved scrollbar column
  REQUIRE(tree.on_event(press(4, 1))); // actual painted expander
  CHECK(tree.expanded(1));
  tree.draw(screen);
  CHECK(screen.text_at(4, 1) == "-");
  CHECK(screen.text_at(7, 2) == "子");
  CHECK(screen.text_at(8, 2) == kContinuation);
  REQUIRE(tree.on_event(press(8, 2))); // second display column of CJK
  CHECK(tree.selected() == 2);
  CHECK(tree.expanded(1));
  REQUIRE(tree.set_label(2, "e\u0301界\033[0mX"));
  CHECK(tree.label(2) == "e\u0301界X");
  tree.draw(screen);
  CHECK(screen.text_at(7, 2) == "e\u0301");
  CHECK(screen.text_at(8, 2) == "界");
  CHECK(screen.text_at(9, 2) == kContinuation);
  CHECK(screen.text_at(10, 2).empty());
  tree.set_geometry({2, 1, 8, 3}); // one less column: wide glyph no longer fits
  tree.draw(screen);
  CHECK(screen.text_at(7, 2) == "e\u0301");
  CHECK(screen.text_at(8, 2).empty());
  CHECK(screen.text_at(9, 2).empty());
}

TEST_CASE("TreeView deep indentation clamps and retains a label column",
          "[treeview]") {
  TreeView tree;
  tree.set_geometry({2, 1, 7, 2});
  tree.set_style(BorderStyle::Ascii);
  std::vector<TreeNodeDesc> nodes;
  for (TreeNodeId id = 1; id <= 512; ++id)
    nodes.push_back({id, id - 1, "Z"});
  REQUIRE(tree.set_nodes(std::move(nodes)));
  REQUIRE(tree.set_selected(512));
  CHECK(tree.visible_row_count() == 512);
  CHECK(tree.row_of(512) == 511);
  CHECK(tree.viewport() == ScrollbarViewport{512, 510, 2});
  Screen screen{12, 5};
  for (const int indent : {-100, 1, 8, 100}) {
    tree.set_indent(indent);
    tree.draw(screen);
    CHECK(row_text(screen, 2, 2, 6).find('Z') != std::string::npos);
    CHECK(screen.text_at(2, 2) == "*");
  }
  // Check both ends of the clamp in a wider, shallow row so saturation of the
  // viewport cannot make an incorrect indent appear correct.
  REQUIRE(tree.set_selected(2));
  tree.set_geometry({2, 1, 24, 2});
  tree.set_scroll_offset(0);
  Screen wide{28, 4};
  tree.set_indent(-100);
  tree.draw(wide);
  const auto low = row_text(wide, 2);
  tree.set_indent(1);
  tree.draw(wide);
  CHECK(row_text(wide, 2) == low);
  tree.set_indent(8);
  tree.draw(wide);
  const auto high = row_text(wide, 2);
  CHECK(high != low);
  tree.set_indent(100);
  tree.draw(wide);
  CHECK(row_text(wide, 2) == high);
}

TEST_CASE("TreeView wide visible rows and hidden descendants stay bounded",
          "[treeview][large]") {
  constexpr int siblings = 10000;
  constexpr int children = 9;
  constexpr TreeNodeId last_root = 200000;
  std::vector<TreeNodeDesc> nodes{{1, 0, "top"}};
  for (int i = 0; i < siblings; ++i) {
    const auto id = static_cast<TreeNodeId>(i + 2);
    nodes.push_back({id, 1, "branch with a long non-SSO label"});
    for (int j = 0; j < children; ++j)
      nodes.push_back({static_cast<TreeNodeId>(siblings + 2 + i * children + j),
                       id, "hidden child"});
  }
  nodes.push_back({last_root, 0, "last root"});
  TreeView tree;
  tree.set_geometry({0, 0, 20, 5});
  REQUIRE(tree.set_nodes(std::move(nodes)));
  expect_rows(tree, {1, last_root});
  REQUIRE(tree.contains(100001));
  CHECK_FALSE(tree.row_of(100001));
  REQUIRE(tree.set_expanded(1, true));
  CHECK(tree.visible_row_count() == siblings + 2);
  CHECK(detail::TreeViewProbe::expanded(tree) == siblings);
  CHECK(tree.node_at_row(siblings) == siblings + 1);
  CHECK(tree.node_at_row(siblings + 1) == last_root);

  Screen screen{20, 5};
  tree.set_scroll_offset(5000);
  CHECK(tree.viewport() == ScrollbarViewport{siblings + 2, 5000, 5});
  // No timing assumptions and no warm-up required. The labels are long but
  // every painted grapheme fits inline in Screen, so even Screen's spill-map
  // exception to allocation-free drawing does not apply here.
  CHECK(tree_test::draw_allocations(tree, screen) == 0);
  CHECK(detail::TreeViewProbe::drawn(tree) == 5);
  for (int y = 0; y < 5; ++y) {
    CHECK(tree.node_at_row(5000 + y) == 5001 + y);
    CHECK(row_text(screen, y).find("branch") != std::string::npos);
    CHECK(row_text(screen, y).find("hidden") == std::string::npos);
  }
  CHECK(tree_test::draw_allocations(tree, screen) == 0);
  CHECK(detail::TreeViewProbe::drawn(tree) == 5);

  constexpr TreeNodeId branch = 5001;
  constexpr TreeNodeId first_child = siblings + 2 + (branch - 2) * children;
  REQUIRE(tree.set_expanded(branch, true));
  CHECK(tree.visible_row_count() == siblings + 2 + children);
  CHECK(detail::TreeViewProbe::expanded(tree) == children);
  CHECK(tree.row_of(branch) == 5000);
  for (int j = 0; j < children; ++j)
    CHECK(tree.node_at_row(5001 + j) == first_child + j);
  CHECK(tree.node_at_row(5001 + children) == branch + 1);
  CHECK(tree.row_of(last_root) == siblings + 1 + children);
  tree.draw(screen);
  CHECK(detail::TreeViewProbe::drawn(tree) == 5);
  CHECK(row_text(screen, 1).find("hidden") != std::string::npos);

  REQUIRE(tree.set_expanded(branch, false));
  CHECK(tree.visible_row_count() == siblings + 2);
  CHECK(detail::TreeViewProbe::expanded(tree) <= children);
  CHECK_FALSE(tree.row_of(first_child));
  CHECK(tree.row_of(last_root) == siblings + 1);
  REQUIRE(tree.set_expanded(1, false));
  CHECK(detail::TreeViewProbe::expanded(tree) <= siblings);
  expect_rows(tree, {1, last_root});
  CHECK(tree_test::draw_allocations(tree, screen) == 0);
  CHECK(detail::TreeViewProbe::drawn(tree) == 2);
  CHECK(tree.viewport() == ScrollbarViewport{2, 0, 5});

  // Expanding a hidden branch changes no visible rows and visits no hidden
  // children until the enclosing root actually becomes visible/expanded.
  REQUIRE(tree.set_expanded(branch, true));
  CHECK(detail::TreeViewProbe::expanded(tree) == 0);
  expect_rows(tree, {1, last_root});
  REQUIRE(tree.set_expanded(1, true));
  CHECK(tree.visible_row_count() == siblings + 2 + children);
  CHECK(detail::TreeViewProbe::expanded(tree) == siblings + children);
  CHECK(tree.row_of(first_child) == 5001);
}

TEST_CASE("TreeView keyboard navigation and callbacks follow visible preorder",
          "[treeview][keyboard]") {
  Calls calls;
  TreeView tree;
  calls.bind(tree);
  tree.set_geometry({0, 0, 16, 2});
  REQUIRE(tree.set_nodes(forest()));
  CHECK(tree.selected() == 10);
  REQUIRE(tree.on_event(key(Key::Home))); // boundary, no callback
  REQUIRE(tree.on_event(key(Key::Up)));
  REQUIRE(tree.on_event(key(Key::Right))); // expand root, stay on it
  CHECK(tree.selected() == 10);
  expect_rows(tree, {10, 30, 20, 40});
  REQUIRE(tree.on_event(key(Key::Right))); // first child
  CHECK(tree.selected() == 30);
  REQUIRE(tree.on_event(key(Key::Down, 0, false, KeyAction::Repeat)));
  CHECK(tree.selected() == 20);
  REQUIRE(tree.on_event(key(Key::Right))); // expand deeper branch
  REQUIRE(tree.on_event(key(Key::Right))); // first child
  CHECK(tree.selected() == 21);
  CHECK(tree.viewport() == ScrollbarViewport{5, 2, 2});
  REQUIRE(tree.on_event(key(Key::Enter)));
  REQUIRE(tree.on_event(key(Key::Left))); // parent
  CHECK(tree.selected() == 20);
  REQUIRE(tree.on_event(key(Key::Left))); // collapse
  CHECK_FALSE(tree.expanded(20));
  REQUIRE(tree.on_event(key(Key::Left))); // root
  CHECK(tree.selected() == 10);
  REQUIRE(tree.on_event(ch(U' '))); // collapse root
  expect_rows(tree, {10, 40});
  REQUIRE(tree.on_event(key(Key::End)));
  CHECK(tree.selected() == 40);
  REQUIRE(tree.on_event(key(Key::Right)));
  REQUIRE(tree.on_event(key(Key::End)));
  CHECK(tree.selected() == 41);
  REQUIRE(tree.on_event(key(Key::PageDown))); // no-op at end
  REQUIRE(tree.on_event(key(Key::PageUp)));
  CHECK(tree.selected() == 10);
  REQUIRE(tree.on_event(key(Key::PageUp))); // no-op at beginning
  REQUIRE(tree.on_event(key(Key::PageDown)));
  CHECK(tree.selected() == 41);
  REQUIRE(tree.on_event(key(Key::Home)));
  CHECK(tree.selected() == 10);

  CHECK_FALSE(tree.on_event(release(Key::Down)));
  CHECK_FALSE(tree.on_event(KeyEvent{.key = Key::Down, .ctrl = true}));
  CHECK_FALSE(tree.on_event(KeyEvent{.key = Key::Down, .alt = true}));
  CHECK_FALSE(tree.on_event(ch(U'x')));
  CHECK(calls.activations == std::vector<TreeNodeId>{21});
  CHECK(calls.selections ==
        std::vector<TreeNodeId>{30, 20, 21, 20, 10, 40, 41, 10, 41, 10});
  CHECK(calls.expansions == std::vector<std::pair<TreeNodeId, bool>>{
        {10, true}, {20, true}, {20, false}, {10, false}, {40, true}});
}

TEST_CASE("TreeView mouse selection, expanders, scrolling and mirrored bar",
          "[treeview][mouse]") {
  Calls calls;
  TreeView tree;
  calls.bind(tree);
  tree.set_geometry({3, 2, 14, 4});
  tree.set_style(BorderStyle::Ascii);
  auto nodes = roots(20);
  nodes.push_back({100, 1, "child"});
  REQUIRE(tree.set_nodes(std::move(nodes)));
  Screen screen{20, 9};
  tree.draw(screen);
  REQUIRE(screen.text_at(5, 2) == "+");
  REQUIRE(tree.on_event(press(5, 2)));
  CHECK(tree.expanded(1));
  CHECK(tree.selected() == 1);
  tree.draw(screen);
  REQUIRE(screen.text_at(8, 3) == "c");
  REQUIRE(tree.on_event(press(8, 3)));
  CHECK(tree.selected() == 100);
  CHECK_FALSE(tree.on_event(press(2, 2)));
  CHECK_FALSE(tree.on_event(press(8, 4, 2)));
  CHECK_FALSE(tree.on_event(drag(8, 4)));
  CHECK_FALSE(tree.on_event(motion(8, 4)));

  REQUIRE(tree.on_event(wheel(8, 3)));
  CHECK(tree.viewport() == ScrollbarViewport{21, 3, 4});
  CHECK(tree.selected() == 100); // wheel scrolls view, not selection
  tree.draw(screen);
  CHECK(tree.viewport().offset == 3); // no snap-back when painted
  CHECK(screen.text_at(16, 5) == "|"); // track below thumb
  REQUIRE(tree.on_event(press(16, 5)));
  CHECK(tree.viewport().offset == 7);
  CHECK(tree.selected() == 100);
  tree.draw(screen);
  CHECK(screen.text_at(16, 2) == "|");
  REQUIRE(tree.on_event(press(16, 2)));
  CHECK(tree.viewport().offset == 3);

  // The exposed tuple is accepted verbatim by the real standalone scrollbar;
  // a user-generated offset goes back through the TreeView setter.
  Scrollbar bar;
  bar.set_geometry({18, 2, 1, 4});
  REQUIRE(bar.set_viewport(tree.viewport()));
  bar.on_change([&](int offset) { tree.set_scroll_offset(offset); });
  REQUIRE(bar.on_event(key(Key::End)));
  CHECK(bar.viewport() == tree.viewport());
  CHECK(tree.viewport() == ScrollbarViewport{21, 17, 4});
  CHECK(tree.selected() == 100);
  tree.draw(screen);
  CHECK(screen.text_at(16, 5) == "#");
  REQUIRE(tree.on_event(press(8, 2))); // row 17 = root 17, not screen row 0
  CHECK(tree.selected() == 17);
  CHECK(calls.selections == std::vector<TreeNodeId>{100, 17});
  CHECK(calls.expansions == std::vector<std::pair<TreeNodeId, bool>>{{1, true}});
  CHECK(calls.activations.empty());

  tree.set_scroll_offset(std::numeric_limits<int>::min());
  CHECK(tree.viewport().offset == 0);
  tree.set_scroll_offset(std::numeric_limits<int>::max());
  CHECK(tree.viewport().offset == 17);
  tree.set_geometry({3, 2, 14, 30});
  CHECK(tree.viewport() == ScrollbarViewport{21, 0, 30});
  CHECK_FALSE(tree.scrollbar_visible());
  REQUIRE(bar.set_viewport(tree.viewport()));
  tree.set_geometry({3, 2, 14, 0});
  REQUIRE(bar.set_viewport(tree.viewport()));
  CHECK(bar.viewport() == tree.viewport());
  CHECK(calls.selections.size() == 2);
}

TEST_CASE("TreeView callbacks can clear, replace and destroy mid-dispatch",
          "[treeview][lifetime]") {
  // Mutate each callback's own std::function as well as the node storage;
  // code must invoke a copy and not dereference the owner after dispatch.
  TreeView tree;
  tree.set_geometry({0, 0, 12, 3});
  REQUIRE(tree.set_nodes(forest()));
  int invoked = 0;
  tree.on_selection_change([&](TreeNodeId id) {
    CHECK(id == 40);
    tree.clear();
    tree.on_selection_change({});
    ++invoked;
  });
  REQUIRE(tree.on_event(key(Key::Down)));
  CHECK(invoked == 1);
  CHECK_FALSE(tree.selected());

  REQUIRE(tree.set_nodes(forest()));
  tree.on_expanded_change([&](TreeNodeId id, bool open) {
    CHECK(id == 10);
    CHECK(open);
    REQUIRE(tree.set_nodes({{99, 0, "replacement"}}));
    tree.on_expanded_change({});
    ++invoked;
  });
  REQUIRE(tree.on_event(key(Key::Right)));
  CHECK(invoked == 2);
  expect_rows(tree, {99});

  // Exercise destruction through every dispatch family, including mouse
  // expander and row branches (ASan checks the return path).
  for (const auto& event : {key(Key::Enter), key(Key::Down), key(Key::Right),
                            press(2, 0), press(4, 1)}) {
    auto owned = std::make_unique<TreeView>();
    owned->set_geometry({0, 0, 12, 3});
    REQUIRE(owned->set_nodes(forest()));
    int destroyed = 0;
    owned->on_select([&](TreeNodeId) { ++destroyed; owned.reset(); });
    owned->on_selection_change([&](TreeNodeId) {
      ++destroyed;
      owned.reset();
    });
    owned->on_expanded_change([&](TreeNodeId, bool) {
      ++destroyed;
      owned.reset();
    });
    REQUIRE(owned->on_event(event));
    CHECK(destroyed == 1);
    CHECK_FALSE(owned);
  }
}

TEST_CASE("TreeView tiny and offscreen rectangles respect adjacent widgets",
          "[treeview][failure]") {
  TreeView tree;
  REQUIRE(tree.set_nodes({{1, 0, "界e\u0301界"}, {2, 1, "界"},
                          {3, 0, "B"}}));
  REQUIRE(tree.set_expanded(1, true));
  REQUIRE(tree.set_selected(2));
  for (const auto area :
       {Rect{2, 2, 0, 0}, Rect{2, 2, 1, 1}, Rect{2, 2, 2, 1},
        Rect{-5, -5, 3, 3}, Rect{6, 5, 4, 4}, Rect{-2, 1, 4, 2},
        Rect{5, 1, 4, 2}}) {
    INFO("rect " << area.x << "," << area.y << " " << area.w << "x" << area.h);
    Screen screen{6, 5};
    for (int y = 0; y < screen.rows(); ++y)
      screen.write_text(0, y, "!!!!!!", {1, 2, 3}, {4, 5, 6}, Attr::Reverse);
    const Cell sentinel = screen.at(0, 0);
    tree.set_geometry(area);
    tree.draw(screen);
    for (int y = 0; y < screen.rows(); ++y)
      for (int x = 0; x < screen.cols(); ++x)
        if (!area.contains(x, y))
          CHECK(screen.at(x, y) == sentinel);
    if (area.w > 0 && area.h > 0 && area.x == 2)
      CHECK(screen.at(2, 2) != sentinel); // not a vacuous all-no-op draw
  }
}

TEST_CASE("TreeView ASCII branch chrome and marker reach a colorless terminal",
          "[treeview][glyphs]") {
  TreeView tree;
  tree.set_geometry({0, 0, 12, 4});
  tree.set_style(BorderStyle::Ascii);
  REQUIRE(tree.set_nodes({{1, 0, "same"}, {2, 1, "same"},
                          {3, 1, "same"}, {4, 0, "same", true}}));
  REQUIRE(tree.set_expanded(1, true));
  REQUIRE(tree.set_selected(2));
  Screen screen{12, 4};
  tree.draw(screen);
  CHECK(screen.text_at(2, 0) == "-");
  CHECK(screen.text_at(2, 3) == "+");
  CHECK(screen.text_at(2, 1) == "|");
  CHECK(screen.text_at(2, 2) == "`");
  for (int y = 0; y < 4; ++y)
    for (int x = 0; x < 12; ++x)
      for (unsigned char byte : screen.text_at(x, y))
        CHECK(byte < 128);

  FallbackDriver driver;
  std::string out;
  driver.set_output(&out);
  Renderer renderer(driver);
  renderer.present(screen);
  renderer.flush();
  TerminalGrid terminal{12, 4};
  terminal.feed(out);
  CHECK(terminal.at(0, 0).text == " ");
  CHECK(terminal.at(0, 1).text == "*");
  CHECK(terminal.at(0, 2).text == " ");
  CHECK(terminal.row_text(1).substr(5, 4) == "same");
  CHECK(terminal.row_text(2).substr(5, 4) == "same");
  // Disabling marker removes the sole selection mark; re-enabling moves it.
  tree.set_marker_enabled(false);
  tree.draw(screen);
  CHECK(row_text(screen, 1).find('*') == std::string::npos);
  tree.set_marker_enabled(true);
  REQUIRE(tree.set_selected(3));
  tree.draw(screen);
  CHECK(screen.text_at(0, 1).empty());
  CHECK(screen.text_at(0, 2) == "*");
}

TEST_CASE("TreeView theme roles apply while local overrides win",
          "[treeview][theme]") {
  TreeView tree;
  tree.set_geometry({0, 0, 16, 4});
  REQUIRE(tree.set_nodes(roots(20)));
  Theme palette;
  palette.content_fg = {1, 2, 3};
  palette.content_bg = {4, 5, 6};
  palette.selection_fg = {7, 8, 9};
  palette.selection_bg = {10, 11, 12};
  palette.muted = {13, 14, 15};
  palette.accent = {16, 17, 18};
  palette.glyphs = BorderStyle::Ascii;
  tree.set_theme(palette);
  Screen screen{16, 4};
  tree.draw(screen);
  CHECK(screen.text_at(0, 0) == "*");
  CHECK(screen.at(0, 0).fg == palette.selection_fg);
  CHECK(screen.at(0, 0).bg == palette.selection_bg);
  CHECK(screen.at(3, 1).fg == palette.content_fg);
  CHECK(screen.at(3, 1).bg == palette.content_bg);
  CHECK(screen.at(15, 0).fg == palette.accent);
  CHECK(screen.at(15, 1).fg == palette.muted);
  CHECK(screen.at(15, 1).bg == palette.content_bg);

  tree.set_colors({21, 22, 23}, {24, 25, 26});
  tree.set_selected_colors({27, 28, 29}, {30, 31, 32});
  tree.set_scrollbar_colors({33, 34, 35}, {36, 37, 38});
  tree.set_style(BorderStyle::Single);
  tree.clear_theme();
  tree.set_theme(palette);
  tree.draw(screen);
  CHECK(screen.text_at(0, 0) == "▸");
  CHECK(screen.at(0, 0).fg == Rgb{27, 28, 29});
  CHECK(screen.at(0, 0).bg == Rgb{30, 31, 32});
  CHECK(screen.at(3, 1).fg == Rgb{21, 22, 23});
  CHECK(screen.at(3, 1).bg == Rgb{24, 25, 26});
  CHECK(screen.at(15, 0).fg == Rgb{36, 37, 38});
  CHECK(screen.at(15, 1).fg == Rgb{33, 34, 35});
  CHECK(screen.at(15, 1).bg == Rgb{24, 25, 26});

  TreeView before_theme;
  REQUIRE(before_palette.set_nodes({{1, 0, "a"}, {2, 0, "b"}}));
  before_palette.set_geometry({0, 0, 16, 4});
  before_palette.set_selected_colors(theme::kFocusFg, theme::kFocusBg);
  before_palette.set_style(BorderStyle::Single);
  before_palette.set_theme(palette);
  before_palette.draw(screen);
  CHECK(screen.text_at(0, 0) == "▸");
  CHECK(screen.at(0, 0).fg == theme::kFocusFg);
  CHECK(screen.at(0, 0).bg == theme::kFocusBg);
  CHECK(screen.at(3, 1).fg == palette.content_fg);
}
