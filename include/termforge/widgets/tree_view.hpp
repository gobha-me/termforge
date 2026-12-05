#pragma once

// TermForge -- an owned, id-keyed tree of sanitized labels. Visible rows are
// maintained separately from the loaded nodes; rendering never walks a
// collapsed subtree.

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "termforge/widgets/glyphs.hpp"
#include "termforge/widgets/scrollbar.hpp"
#include "termforge/widgets/theme.hpp"
#include "termforge/widgets/widget.hpp"

namespace termforge {

using TreeNodeId = std::uint64_t;
inline constexpr TreeNodeId kTreeRoot = 0;

struct TreeNodeDesc {
  TreeNodeId id{};
  TreeNodeId parent{kTreeRoot};
  std::string label;
  bool has_children{false}; // May advertise an empty branch; no lazy callback.
};

namespace detail {
struct TreeViewProbe;
}

class TreeView final : public Widget {
 public:
  static constexpr int kMaxNodes = 1 << 22;

  // Sibling order follows descriptor order, regardless of where a parent
  // appears in the input. Invalid input leaves the entire widget unchanged.
  [[nodiscard]] auto set_nodes(std::vector<TreeNodeDesc> nodes)
      -> std::expected<void, ErrorEvent>;
  [[nodiscard]] auto set_label(TreeNodeId id, std::string label)
      -> std::expected<void, ErrorEvent>;
  auto clear() -> void;

  // Silent setters. Unknown nodes and leaves refuse expansion. Selection
  // reveals its ancestors and scrolls into view; nullopt is valid only when
  // the tree is empty.
  auto set_expanded(TreeNodeId id, bool expanded) -> bool;
  auto set_selected(std::optional<TreeNodeId> id) -> bool;
  [[nodiscard]] auto selected() const noexcept -> std::optional<TreeNodeId>;
  [[nodiscard]] auto expanded(TreeNodeId id) const noexcept -> bool;
  [[nodiscard]] auto contains(TreeNodeId id) const noexcept -> bool;
  // A borrowed view into the owned, sanitized label; invalidated by label
  // replacement, set_nodes, clear or destruction.
  [[nodiscard]] auto label(TreeNodeId id) const
      -> std::optional<std::string_view>;
  [[nodiscard]] auto visible_row_count() const noexcept -> int;
  [[nodiscard]] auto row_of(TreeNodeId id) const noexcept -> std::optional<int>;
  [[nodiscard]] auto node_at_row(int row) const noexcept
      -> std::optional<TreeNodeId>;

  auto on_select(std::function<void(TreeNodeId)> cb) -> void {
    m_on_select = std::move(cb);
  }
  auto on_selection_change(std::function<void(TreeNodeId)> cb) -> void {
    m_on_selection_change = std::move(cb);
  }
  auto on_expanded_change(std::function<void(TreeNodeId, bool)> cb) -> void {
    m_on_expanded_change = std::move(cb);
  }

  [[nodiscard]] auto viewport() const noexcept -> ScrollbarViewport;
  auto set_scroll_offset(int offset) -> void;

  auto set_colors(Rgb fg, Rgb bg) -> void;
  auto set_selected_colors(Rgb fg, Rgb bg) -> void;
  auto set_scrollbar_colors(Rgb track_fg, Rgb thumb_fg) -> void;
  auto set_style(BorderStyle style) -> void;
  auto set_marker_enabled(bool on) -> void;
  auto set_indent(int cols) -> void;
  [[nodiscard]] auto style() const noexcept -> BorderStyle { return m_style; }
  [[nodiscard]] auto marker_enabled() const noexcept -> bool {
    return m_marker_enabled;
  }
  [[nodiscard]] auto scrollbar_visible() const noexcept -> bool;

  auto draw(Screen& screen) -> void override;
  auto on_event(const Event& ev) -> bool override;

 private:
  struct Node {
    TreeNodeId id;
    std::string label;
    std::vector<Screen::PreparedSpill> spills;
    int label_width;
    int parent; // preorder index, -1 for root's children
    int depth;
    int subtree_end; // exclusive preorder index (includes hidden nodes)
    int ancestor_pipes;
    bool has_children;
    bool has_next_sibling;
    bool expanded;
  };

  // Persistent paths of branch-continuation positions, independent of node
  // storage. Only nonblank pipes are linked, so drawing clamped indentation
  // never has to walk the node's ancestors.
  struct Pipe {
    int previous;
    int column_level;
  };

  struct RowLayout {
    int gutter;
    int branch;
    int expander; // -1 when there is no room
    int label;
    int width; // exclusive content column (before scrollbar)
  };

  auto on_theme_changed() -> void override;
  [[nodiscard]] auto index_of(TreeNodeId id) const noexcept -> int;
  [[nodiscard]] auto row_index(int index) const noexcept -> int;
  [[nodiscard]] auto row_layout(const Node& node) const noexcept -> RowLayout;
  auto ensure_visible() -> void;
  auto user_select(int row) -> void;
  auto user_toggle(TreeNodeId id) -> void;

  // Preorder indices remain stable until set_nodes; the visible vector is a
  // sorted subsequence of those indices. Splicing shifts indices, not nodes,
  // and row_of can binary-search without reindexing the unaffected suffix.
  std::vector<Node> m_nodes;
  std::unordered_map<TreeNodeId, int> m_index;
  std::vector<Pipe> m_pipes;
  std::vector<int> m_visible;
  int m_selected{-1};
  int m_scroll{0};

  // Deterministic operation counters for the independent acceptance tests.
  friend struct detail::TreeViewProbe;
  int m_last_draw_visits{0};
  int m_last_expand_visits{0};

  bool m_colors_override{false}, m_selected_override{false};
  bool m_scrollbar_override{false}, m_style_override{false};
  Rgb m_fg{theme::kFg}, m_bg{theme::kBg};
  Rgb m_selected_fg{theme::kFocusFg}, m_selected_bg{theme::kFocusBg};
  Rgb m_track_fg{theme::kDim}, m_thumb_fg{theme::kFocusBg};
  BorderStyle m_style{BorderStyle::Single};
  bool m_marker_enabled{true};
  int m_indent{2};

  std::function<void(TreeNodeId)> m_on_select;
  std::function<void(TreeNodeId)> m_on_selection_change;
  std::function<void(TreeNodeId, bool)> m_on_expanded_change;
};

} // namespace termforge
