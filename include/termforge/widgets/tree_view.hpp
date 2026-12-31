#pragma once

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "termforge/widgets/glyphs.hpp"
#include "termforge/widgets/scrollbar.hpp"
#include "termforge/widgets/widget.hpp"

namespace termforge {

using TreeNodeId = std::uint64_t;
inline constexpr TreeNodeId kTreeRoot = 0;

struct TreeNodeDesc {
  TreeNodeId id{};
  TreeNodeId parent{kTreeRoot};
  std::string label;
  bool has_children{false}; // Reserved hint. Only loaded children affect rows.
};

namespace detail {
struct TreeViewProbe;
}

class TreeView final : public Widget {
 public:
  static constexpr int kMaxNodes = 1 << 22;

  // Sibling order is descriptor order. A validation error leaves all state
  // intact. Returned labels borrow the stored, sanitized text.
  [[nodiscard]] auto set_nodes(std::vector<TreeNodeDesc> nodes)
      -> std::expected<void, ErrorEvent>;
  [[nodiscard]] auto set_label(TreeNodeId id, std::string label)
      -> std::expected<void, ErrorEvent>;
  auto clear() -> void;

  // Setters are silent. Unknown ids are refused, as are expansion requests
  // for leaves. Selection can be empty only when the tree is empty.
  auto set_expanded(TreeNodeId id, bool expanded) -> bool;
  auto set_selected(std::optional<TreeNodeId> id) -> bool;
  [[nodiscard]] auto selected() const noexcept -> std::optional<TreeNodeId>;
  [[nodiscard]] auto expanded(TreeNodeId id) const noexcept -> bool;
  [[nodiscard]] auto contains(TreeNodeId id) const noexcept -> bool;
  [[nodiscard]] auto label(TreeNodeId id) const
      -> std::optional<std::string_view>;
  [[nodiscard]] auto visible_row_count() const noexcept -> int;
  [[nodiscard]] auto row_of(TreeNodeId id) const noexcept -> std::optional<int>;
  [[nodiscard]] auto node_at_row(int row) const noexcept
      -> std::optional<TreeNodeId>;

  auto on_select(std::function<void(TreeNodeId)> callback) -> void {
    m_on_select = std::move(callback);
  }
  auto on_selection_change(std::function<void(TreeNodeId)> callback) -> void {
    m_on_selection_change = std::move(callback);
  }
  auto on_expanded_change(std::function<void(TreeNodeId, bool)> callback)
      -> void {
    m_on_expanded_change = std::move(callback);
  }

  [[nodiscard]] auto viewport() const noexcept -> ScrollbarViewport;
  auto set_scroll_offset(int offset) -> void;

  auto set_colors(Rgb fg, Rgb bg) -> void;
  auto set_selected_colors(Rgb fg, Rgb bg) -> void;
  auto set_scrollbar_colors(Rgb track_fg, Rgb thumb_fg) -> void;
  auto set_style(BorderStyle style) -> void;
  auto set_marker_enabled(bool enabled) -> void;
  auto set_indent(int cols) -> void;

  auto draw(Screen& screen) -> void override;
  auto on_event(const Event& event) -> bool override;

 private:
  friend struct detail::TreeViewProbe;
  static constexpr int kNone = -1;

  struct Node {
    TreeNodeId id{};
    std::string label;
    int label_width{0};
    int parent{kNone};
    int first_child{kNone};
    int next_sibling{kNone};
    int depth{0};
    int preorder{0};
    int subtree_end{0};
    int pipe_head{kNone};
    bool expanded{false};
  };

  // Shared lists of branch continuations, as paint data for each row.
  struct Pipe {
    int depth;
    int previous;
  };

  struct Tree {
    std::vector<Node> nodes;
    std::unordered_map<TreeNodeId, int> by_id;
    std::vector<int> preorder;
    std::vector<int> visible; // sorted preorder positions, not node indices
    std::vector<Pipe> pipes;

    [[nodiscard]] auto find(TreeNodeId id) const noexcept -> int;
    [[nodiscard]] auto at_rank(int rank) const noexcept -> const Node&;
    auto append_visible(std::vector<int>& rows, int first, int end,
                        std::span<const int> reveal = {}) const -> void;
  };

  struct RowLayout {
    int lanes;
    int expander; // column relative to the widget, or kNone
    int label;
  };

  auto on_theme_changed() -> void override;
  auto show_descendants(const Node& node, std::span<const int> reveal = {})
      -> void;
  auto ensure_visible() -> void;
  [[nodiscard]] auto selected_row() const noexcept -> int;
  [[nodiscard]] auto gutter_cols() const noexcept -> int;
  [[nodiscard]] auto content_width() const noexcept -> int;
  [[nodiscard]] auto row_layout(const Node& node, int gutter,
                                int width) const noexcept -> RowLayout;
  auto select_row(int row) -> bool;
  auto toggle(TreeNodeId id) -> bool;
  auto on_key(const KeyEvent& key) -> bool;
  auto on_mouse(const MouseEvent& mouse) -> bool;

  Tree m_tree;
  int m_selected{kNone}; // index in Tree::nodes
  int m_scroll{0};
  int m_indent{2};
  Rgb m_fg{theme::kFg}, m_bg{theme::kBg};
  Rgb m_selected_fg{theme::kFocusFg}, m_selected_bg{theme::kFocusBg};
  Rgb m_track_fg{theme::kDim}, m_thumb_fg{theme::kFocusBg};
  BorderStyle m_style{BorderStyle::Single};
  bool m_marker_enabled{true};
  bool m_colors_override{false};
  bool m_selected_override{false};
  bool m_scrollbar_override{false};
  bool m_style_override{false};
  std::function<void(TreeNodeId)> m_on_select;
  std::function<void(TreeNodeId)> m_on_selection_change;
  std::function<void(TreeNodeId, bool)> m_on_expanded_change;

  // Counts row processing at the actual draw and visibility walks.
  int m_draw_visits{0};
  int m_expansion_visits{0};
};

} // namespace termforge
