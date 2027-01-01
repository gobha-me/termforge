#include "termforge/widgets/tree_view.hpp"

#include <algorithm>
#include <limits>

#include "termforge/widgets/detail/callback.hpp"
#include "termforge/widgets/detail/scroll.hpp"
#include "termforge/widgets/detail/scrollbar.hpp"
#include "termforge/widgets/detail/viewport.hpp"
#include "termforge/widgets/detail/width.hpp"

namespace termforge {
namespace {

auto tree_error(std::string message) -> std::unexpected<ErrorEvent> {
  return std::unexpected(
      ErrorEvent{Severity::Warning, "TreeView", std::move(message)});
}

auto label_width(std::string_view text) -> int {
  // Every sanitized UTF-8 scalar occupies at most as many cells as bytes.
  constexpr int limit = std::numeric_limits<int>::max();
  return text.size() < limit ? detail::display_width(text) : limit;
}

} // namespace

auto TreeView::Tree::find(TreeNodeId id) const noexcept -> int {
  const auto it = by_id.find(id);
  return it == by_id.end() ? kNone : it->second;
}

auto TreeView::Tree::at_rank(int rank) const noexcept -> const Node& {
  return nodes[preorder[rank]];
}

auto TreeView::Tree::append_visible(std::vector<int>& rows, int first, int end,
                                    std::span<const int> reveal) const -> void {
  for (int rank = first; rank < end;) {
    const auto& node = at_rank(rank);
    rows.push_back(rank);
    // Selection reveal stages a deepest-first list of closed ancestors.
    // Treat them as expanded until the splice succeeds.
    if (!reveal.empty() && preorder[rank] == reveal.back()) {
      reveal = reveal.first(reveal.size() - 1);
      ++rank;
    } else {
      rank = node.expanded ? rank + 1 : node.subtree_end;
    }
  }
}

auto TreeView::set_nodes(std::vector<TreeNodeDesc> nodes)
    -> std::expected<void, ErrorEvent> {
  if (nodes.size() > kMaxNodes) return tree_error("Too many nodes");
  Tree next;
  const int count = static_cast<int>(nodes.size());
  next.by_id.reserve(nodes.size());
  next.nodes.resize(nodes.size());
  next.preorder.reserve(nodes.size());
  for (int i = 0; i < count; ++i) {
    const auto id = nodes[i].id;
    if (id == kTreeRoot) return tree_error("Node id 0 is reserved");
    if (!next.by_id.emplace(id, i).second)
      return tree_error("Duplicate node id");
    next.nodes[i].id = id;
  }

  // Prepend in reverse descriptor order, so each sibling chain matches
  // the input even when a child's descriptor precedes its parent's.
  int first_root = kNone;
  for (int i = count - 1; i >= 0; --i) {
    auto& node = next.nodes[i];
    const auto parent = nodes[i].parent;
    if (parent != kTreeRoot) {
      node.parent = next.find(parent);
      if (node.parent == kNone) return tree_error("Unknown parent id");
    }
    int& first =
        node.parent == kNone ? first_root : next.nodes[node.parent].first_child;
    node.next_sibling = first;
    first = i;
  }

  // Walk iteratively. With exactly one known parent per non-root, every
  // component unreachable from the roots contains a cycle.
  int pipe_head = kNone;
  for (int i = first_root; i != kNone;) {
    auto& node = next.nodes[i];
    node.preorder = static_cast<int>(next.preorder.size());
    node.pipe_head = pipe_head;
    next.preorder.push_back(i);
    if (node.parent != kNone) node.depth = next.nodes[node.parent].depth + 1;
    if (node.first_child != kNone) {
      if (node.depth > 0 && node.next_sibling != kNone) {
        next.pipes.push_back({node.depth, pipe_head});
        pipe_head = static_cast<int>(next.pipes.size()) - 1;
      }
      i = node.first_child;
      continue;
    }
    while (i != kNone) {
      auto& finished = next.nodes[i];
      finished.subtree_end = static_cast<int>(next.preorder.size());
      if (finished.next_sibling != kNone) {
        i = finished.next_sibling;
        break;
      }
      i = finished.parent;
      if (i != kNone) pipe_head = next.nodes[i].pipe_head;
    }
  }
  if (next.preorder.size() != nodes.size()) return tree_error("Parent cycle");

  for (int i = 0; i < count; ++i) {
    auto& node = next.nodes[i];
    node.label = Screen::sanitize(nodes[i].label);
    node.label_width = label_width(node.label);
    const int old = m_tree.find(node.id);
    node.expanded = old != kNone && m_tree.nodes[old].expanded;
  }

  const int old_row = std::max(0, selected_row());
  int selection = kNone;
  for (int i = m_selected; i != kNone; i = m_tree.nodes[i].parent) {
    selection = next.find(m_tree.nodes[i].id);
    if (selection != kNone) break;
  }
  if (selection != kNone) {
    for (int i = next.nodes[selection].parent; i != kNone;
         i = next.nodes[i].parent)
      next.nodes[i].expanded = true;
  }
  next.append_visible(next.visible, 0, count);
  if (selection == kNone && !next.visible.empty()) {
    const int row =
        std::min(old_row, static_cast<int>(next.visible.size()) - 1);
    selection = next.preorder[next.visible[row]];
  }

  m_tree = std::move(next);
  m_selected = selection;
  ensure_visible();
  mark_dirty();
  return {};
}

auto TreeView::set_label(TreeNodeId id, std::string label)
    -> std::expected<void, ErrorEvent> {
  const int i = m_tree.find(id);
  if (i == kNone) return tree_error("Unknown node id");
  auto& node = m_tree.nodes[i];
  node.label = Screen::sanitize(label);
  node.label_width = label_width(node.label);
  mark_dirty();
  return {};
}

auto TreeView::clear() -> void {
  m_tree = {};
  m_selected = kNone;
  m_scroll = 0;
  mark_dirty();
}

auto TreeView::show_descendants(const Node& node, std::span<const int> reveal)
    -> void {
  std::vector<int> rows;
  m_tree.append_visible(rows, node.preorder + 1, node.subtree_end, reveal);
  auto& visible = m_tree.visible;
  const auto first =
      std::upper_bound(visible.begin(), visible.end(), node.preorder);
  // The splice can move a suffix of row indices. It never walks their nodes.
  visible.insert(first, rows.begin(), rows.end());
  m_expansion_visits = static_cast<int>(rows.size());
}

auto TreeView::set_expanded(TreeNodeId id, bool expanded) -> bool {
  m_expansion_visits = 0;
  const int i = m_tree.find(id);
  if (i == kNone || m_tree.nodes[i].first_child == kNone) return false;
  auto& node = m_tree.nodes[i];
  if (node.expanded == expanded) return true;

  bool repaired = false;
  auto& visible = m_tree.visible;
  if (std::binary_search(visible.begin(), visible.end(), node.preorder)) {
    if (expanded) {
      show_descendants(node);
    } else {
      const auto first =
          std::upper_bound(visible.begin(), visible.end(), node.preorder);
      const auto last =
          std::lower_bound(first, visible.end(), node.subtree_end);
      visible.erase(first, last);
      const int selection = m_tree.nodes[m_selected].preorder;
      if (selection > node.preorder && selection < node.subtree_end) {
        m_selected = i;
        repaired = true;
      }
    }
  }
  node.expanded = expanded;
  if (repaired)
    ensure_visible();
  else
    set_scroll_offset(m_scroll);
  mark_dirty();
  return true;
}

auto TreeView::set_selected(std::optional<TreeNodeId> id) -> bool {
  if (!id) return m_tree.visible.empty();
  const int i = m_tree.find(*id);
  if (i == kNone) return false;

  if (!row_of(*id)) {
    std::vector<int> reveal;
    for (int p = m_tree.nodes[i].parent; p != kNone; p = m_tree.nodes[p].parent)
      if (!m_tree.nodes[p].expanded) reveal.push_back(p);
    show_descendants(m_tree.nodes[reveal.back()],
                     std::span{reveal}.first(reveal.size() - 1));
    for (const int ancestor : reveal)
      m_tree.nodes[ancestor].expanded = true;
  }
  m_selected = i;
  ensure_visible();
  mark_dirty();
  return true;
}

auto TreeView::selected() const noexcept -> std::optional<TreeNodeId> {
  if (m_selected == kNone) return std::nullopt;
  return m_tree.nodes[m_selected].id;
}

auto TreeView::expanded(TreeNodeId id) const noexcept -> bool {
  const int i = m_tree.find(id);
  return i != kNone && m_tree.nodes[i].first_child != kNone &&
         m_tree.nodes[i].expanded;
}

auto TreeView::contains(TreeNodeId id) const noexcept -> bool {
  return m_tree.find(id) != kNone;
}

auto TreeView::label(TreeNodeId id) const -> std::optional<std::string_view> {
  const int i = m_tree.find(id);
  if (i == kNone) return std::nullopt;
  return m_tree.nodes[i].label;
}

auto TreeView::visible_row_count() const noexcept -> int {
  return static_cast<int>(m_tree.visible.size());
}

auto TreeView::row_of(TreeNodeId id) const noexcept -> std::optional<int> {
  const int i = m_tree.find(id);
  if (i == kNone) return std::nullopt;
  const int rank = m_tree.nodes[i].preorder;
  const auto& rows = m_tree.visible;
  const auto it = std::lower_bound(rows.begin(), rows.end(), rank);
  if (it == rows.end() || *it != rank) return std::nullopt;
  return static_cast<int>(it - rows.begin());
}

auto TreeView::node_at_row(int row) const noexcept
    -> std::optional<TreeNodeId> {
  if (row < 0 || row >= visible_row_count()) return std::nullopt;
  return m_tree.at_rank(m_tree.visible[row]).id;
}

auto TreeView::selected_row() const noexcept -> int {
  return m_selected == kNone ? kNone : *row_of(m_tree.nodes[m_selected].id);
}

auto TreeView::viewport() const noexcept -> ScrollbarViewport {
  const int total = visible_row_count();
  const int height = std::max(0, rect().h);
  // A zero-height viewport still exposes a valid offset to a mirrored bar.
  const int offset =
      detail::clamp_offset(std::clamp(m_scroll, 0, total), total, height);
  return {total, offset, height};
}

auto TreeView::set_scroll_offset(int offset) -> void {
  const auto [total, previous, height] = viewport();
  const int next =
      detail::clamp_offset(std::clamp(offset, 0, total), total, height);
  m_scroll = next;
  if (next != previous) mark_dirty();
}

auto TreeView::ensure_visible() -> void {
  const auto [total, offset, height] = viewport();
  m_scroll = detail::clamp_scroll(offset, selected_row(), total, height);
}

auto TreeView::set_colors(Rgb fg, Rgb bg) -> void {
  m_colors_override = true;
  m_fg = fg;
  m_bg = bg;
  mark_dirty();
}

auto TreeView::set_selected_colors(Rgb fg, Rgb bg) -> void {
  m_selected_override = true;
  m_selected_fg = fg;
  m_selected_bg = bg;
  mark_dirty();
}

auto TreeView::set_scrollbar_colors(Rgb track_fg, Rgb thumb_fg) -> void {
  m_scrollbar_override = true;
  m_track_fg = track_fg;
  m_thumb_fg = thumb_fg;
  mark_dirty();
}

auto TreeView::set_style(BorderStyle style) -> void {
  m_style_override = true;
  m_style = style;
  mark_dirty();
}

auto TreeView::set_marker_enabled(bool enabled) -> void {
  m_marker_enabled = enabled;
  mark_dirty();
}

auto TreeView::set_indent(int cols) -> void {
  m_indent = std::clamp(cols, 1, 8);
  mark_dirty();
}

auto TreeView::on_theme_changed() -> void {
  if (!m_colors_override) {
    m_fg = theme_color(&Theme::content_fg, theme::kFg);
    m_bg = theme_color(&Theme::content_bg, theme::kBg);
  }
  if (!m_selected_override) {
    m_selected_fg = theme_color(&Theme::selection_fg, theme::kFocusFg);
    m_selected_bg = theme_color(&Theme::selection_bg, theme::kFocusBg);
  }
  if (!m_scrollbar_override) {
    m_track_fg = theme_color(&Theme::muted, theme::kDim);
    m_thumb_fg = theme_color(&Theme::accent, theme::kFocusBg);
  }
  if (!m_style_override) m_style = theme_glyphs(BorderStyle::Single);
}

auto TreeView::content_width() const noexcept -> int {
  return rect().w > 1 ? rect().w - 1 : std::max(0, rect().w);
}

auto TreeView::gutter_cols() const noexcept -> int {
  if (!m_marker_enabled) return 0;
  return detail::gutter_cols(mark_glyphs(m_style).selector, rect().w,
                             rect().w > 1 ? 1 : 0);
}

auto TreeView::row_layout(const Node& node, int gutter,
                          int width) const noexcept -> RowLayout {
  const int available = width - gutter;
  if (available < 2) return {0, kNone, gutter};
  const int expander_width = available >= 3 ? 2 : 1;
  const int lanes =
      std::min(node.depth, (available - expander_width - 1) / m_indent);
  const int expander = gutter + lanes * m_indent;
  return {lanes, expander, expander + expander_width};
}

auto TreeView::draw(Screen& screen) -> void {
  m_draw_visits = 0;
  const Rect r = rect();
  const Rect clip = r.intersect({0, 0, screen.cols(), screen.rows()});
  const auto [total, offset, height] = viewport();
  m_scroll = offset;
  if (clip.empty()) {
    clear_dirty();
    return;
  }

  const auto glyphs = tree_glyphs(m_style);
  const int gutter = gutter_cols();
  const int width = content_width();

  for (int y = clip.y; y < clip.y + clip.h; ++y) {
    const auto row = std::int64_t{offset} + (std::int64_t{y} - r.y);
    if (row >= total) {
      screen.fill_rect(clip.x, y, clip.w, clip.y + clip.h - y, m_fg, m_bg);
      break;
    }

    ++m_draw_visits;
    const int i = m_tree.preorder[m_tree.visible[static_cast<int>(row)]];
    const auto& node = m_tree.nodes[i];
    const bool selected = i == m_selected;
    const auto fg = selected ? m_selected_fg : m_fg;
    const auto bg = selected ? m_selected_bg : m_bg;
    const auto attrs =
        selected && focused() && theme_snapshot() ? Attr::Bold : Attr::None;
    screen.fill_rect(clip.x, y, clip.w, 1, fg, bg, attrs);
    const auto paint = [&](int column, std::string_view text) {
      const auto x = std::int64_t{r.x} + column;
      if (x < screen.cols())
        screen.write_text(static_cast<int>(x), y, text, fg, bg, attrs);
    };

    if (selected && gutter > 0) paint(0, mark_glyphs(m_style).selector);
    const auto layout = row_layout(node, gutter, width);
    if (layout.lanes > 0) {
      const int clipped_lanes = node.depth - layout.lanes;
      const int branch = gutter + (layout.lanes - 1) * m_indent;
      const auto connector =
          node.next_sibling == kNone ? glyphs.elbow : glyphs.tee;
      paint(branch, detail::truncate_to_width(connector, m_indent));
      for (int p = node.pipe_head; p != kNone; p = m_tree.pipes[p].previous) {
        const int depth = m_tree.pipes[p].depth;
        if (depth <= clipped_lanes) break;
        paint(gutter + (depth - clipped_lanes - 1) * m_indent, glyphs.pipe);
      }
    }
    if (layout.expander != kNone) {
      const auto glyph = node.first_child == kNone ? glyphs.leaf
                         : node.expanded           ? glyphs.expanded
                                                   : glyphs.collapsed;
      paint(layout.expander, glyph);
    }
    const int label_cols =
        std::min(width - layout.label, std::numeric_limits<int>::max() - 1);
    const auto text = std::string_view{node.label};
    paint(layout.label, node.label_width <= label_cols
                            ? text
                            : detail::truncate_to_width(text, label_cols));
  }

  const auto bar_x = std::int64_t{r.x} + width;
  if (total > height && width < r.w && bar_x >= 0 && bar_x < screen.cols()) {
    detail::draw_scrollbar(screen, {static_cast<int>(bar_x), r.y, 1, height},
                           total, offset, height, scrollbar_glyphs(m_style),
                           m_track_fg, m_thumb_fg, m_bg);
  }
  clear_dirty();
}

auto TreeView::select_row(int row) -> bool {
  const int i = m_tree.preorder[m_tree.visible[row]];
  const bool changed = i != m_selected;
  m_selected = i;
  ensure_visible();
  mark_dirty();
  if (changed)
    detail::invoke_copy(m_on_selection_change, TreeNodeId{m_tree.nodes[i].id});
  return true;
}

auto TreeView::toggle(TreeNodeId id) -> bool {
  const bool open = !expanded(id);
  if (set_expanded(id, open))
    detail::invoke_copy(m_on_expanded_change, id, open);
  return true;
}

auto TreeView::on_key(const KeyEvent& key) -> bool {
  if (key.action == KeyAction::Release || m_selected == kNone) return false;
  const auto& node = m_tree.nodes[m_selected];
  const int row = selected_row();
  const int last = visible_row_count() - 1;
  const int page = std::clamp(rect().h, 0, last);
  switch (key.key) {
    case Key::Up: return select_row(std::max(0, row - 1));
    case Key::Down: return select_row(std::min(last, row + 1));
    case Key::PageUp: return select_row(std::max(0, row - page));
    case Key::PageDown: return select_row(std::min(last, row + page));
    case Key::Home: return select_row(0);
    case Key::End: return select_row(last);
    case Key::Right:
      if (node.first_child == kNone) return true;
      if (!node.expanded) return toggle(node.id);
      return select_row(row + 1);
    case Key::Left:
      if (node.first_child != kNone && node.expanded) return toggle(node.id);
      if (node.parent != kNone)
        return select_row(*row_of(m_tree.nodes[node.parent].id));
      return true;
    case Key::Enter:
      detail::invoke_copy(m_on_select, TreeNodeId{node.id});
      return true;
    case Key::Char:
      return key.ch == U' ' && !key.ctrl && !key.alt && toggle(node.id);
    default: return false;
  }
}

auto TreeView::on_mouse(const MouseEvent& mouse) -> bool {
  const Rect r = rect();
  if (!r.contains(mouse.x, mouse.y)) return false;
  const auto [total, offset, height] = viewport();
  if (mouse.scroll_up || mouse.scroll_down) {
    set_scroll_offset(offset + detail::wheel_delta(mouse.scroll_up));
    return true;
  }
  if (mouse.action() != MouseAction::Press || mouse.button != 0) return false;

  const int x = mouse.x - r.x;
  const int y = mouse.y - r.y;
  const int width = content_width();
  if (x == width && total > height) {
    const auto [top, length] =
        detail::thumb_window(height, total, offset, height);
    if (y < top) set_scroll_offset(offset - height);
    if (y >= top + length) set_scroll_offset(offset + height);
    return true;
  }
  // Cap before adding: a mostly offscreen widget can have an int-sized
  // logical height even with just a handful of visible tree rows.
  if (y >= total - offset) return true;
  const int row = detail::row_item_at(r, 0, offset, total, mouse.y);
  const auto& node = m_tree.at_rank(m_tree.visible[row]);
  if (node.first_child != kNone &&
      x == row_layout(node, gutter_cols(), width).expander)
    return toggle(node.id);
  return select_row(row);
}

auto TreeView::on_event(const Event& event) -> bool {
  if (const auto* key = std::get_if<KeyEvent>(&event)) return on_key(*key);
  if (const auto* mouse = std::get_if<MouseEvent>(&event))
    return on_mouse(*mouse);
  return false;
}

} // namespace termforge
