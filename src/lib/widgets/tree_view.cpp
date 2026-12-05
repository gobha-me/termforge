#include "termforge/widgets/tree_view.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

#include "termforge/widgets/detail/callback.hpp"
#include "termforge/widgets/detail/scroll.hpp"
#include "termforge/widgets/detail/scrollbar.hpp"
#include "termforge/widgets/detail/viewport.hpp"
#include "termforge/widgets/detail/width.hpp"

namespace termforge {
namespace {

auto tree_error(const char* message) -> std::unexpected<ErrorEvent> {
  return std::unexpected(ErrorEvent{Severity::Warning, "TreeView", message});
}

} // namespace

auto TreeView::set_nodes(std::vector<TreeNodeDesc> descs)
    -> std::expected<void, ErrorEvent> {
  if (descs.size() > static_cast<std::size_t>(kMaxNodes))
    return tree_error("Too many tree nodes");

  // Resolve ids before following links, so parents may occur anywhere in
  // the input. All validation and reconstruction use temporary storage.
  const int count = static_cast<int>(descs.size());
  std::unordered_map<TreeNodeId, int> index;
  index.reserve(descs.size());
  for (int i = 0; i < count; ++i) {
    if (descs[static_cast<std::size_t>(i)].id == kTreeRoot)
      return tree_error("Tree node id 0 is reserved");
    if (!index.emplace(descs[static_cast<std::size_t>(i)].id, i).second)
      return tree_error("Duplicate tree node id");
  }

  struct Links {
    int parent{-1}, first{-1}, last{-1}, next{-1};
  };
  // Extra slot for the implicit root. Append preserves input sibling order.
  std::vector<Links> links(descs.size() + 1);
  for (int i = 0; i < count; ++i) {
    int parent = count;
    if (descs[static_cast<std::size_t>(i)].parent != kTreeRoot) {
      const auto it = index.find(descs[static_cast<std::size_t>(i)].parent);
      if (it == index.end()) return tree_error("Unknown tree parent");
      parent = it->second;
    }
    links[static_cast<std::size_t>(i)].parent = parent;
    auto& siblings = links[static_cast<std::size_t>(parent)];
    if (siblings.first < 0)
      siblings.first = i;
    else
      links[static_cast<std::size_t>(siblings.last)].next = i;
    siblings.last = i;
  }

  std::vector<Node> nodes;
  std::vector<Pipe> pipes;
  nodes.reserve(descs.size());
  // Walk the root-reachable forest iteratively. As each node has exactly one
  // parent, any cycle is a disconnected component, detected by the final
  // count. No recursive call stack even for a maximally deep tree.
  int parent = -1;
  for (int src = links[static_cast<std::size_t>(count)].first; src >= 0;) {
    const auto& desc = descs[static_cast<std::size_t>(src)];
    const auto& link = links[static_cast<std::size_t>(src)];
    const int current = static_cast<int>(nodes.size());
    const int depth =
        parent < 0 ? 0 : nodes[static_cast<std::size_t>(parent)].depth + 1;
    int path = parent < 0
                   ? -1
                   : nodes[static_cast<std::size_t>(parent)].ancestor_pipes;
    if (parent >= 0 && nodes[static_cast<std::size_t>(parent)].depth > 0 &&
        nodes[static_cast<std::size_t>(parent)].has_next_sibling) {
      // The parent goes in the next row's indentation, one level left of
      // its own expander. Store the path as continuation positions rather
      // than copying a potentially very deep string per node.
      const int previous = path;
      // Siblings have the same path; reuse the last appended parent's link
      // when possible (otherwise at most one link per loaded node).
      if (!pipes.empty() && pipes.back().previous == previous &&
          pipes.back().column_level == depth - 2) {
        path = static_cast<int>(pipes.size()) - 1;
      } else {
        path = static_cast<int>(pipes.size());
        pipes.push_back({previous, depth - 2});
      }
    }
    auto clean = Screen::sanitize(desc.label);
    const int width = detail::display_width(clean);
    const bool has_children = link.first >= 0 || desc.has_children;
    auto spills = Screen::prepare_spills(clean);
    nodes.push_back({desc.id, std::move(clean), std::move(spills), width,
                     parent, depth, 0, path, has_children, link.next >= 0,
                     has_children && expanded(desc.id)});
    index.at(desc.id) = current;

    if (link.first >= 0) {
      parent = current;
      src = link.first;
      continue;
    }
    // Close finished subtrees on the way to the next sibling.
    int finished = current;
    for (;;) {
      nodes[static_cast<std::size_t>(finished)].subtree_end =
          static_cast<int>(nodes.size());
      if (links[static_cast<std::size_t>(src)].next >= 0) {
        parent = nodes[static_cast<std::size_t>(finished)].parent;
        src = links[static_cast<std::size_t>(src)].next;
        break;
      }
      src = links[static_cast<std::size_t>(src)].parent;
      finished = nodes[static_cast<std::size_t>(finished)].parent;
      if (src == count) {
        src = -1;
        break;
      }
    }
  }
  if (nodes.size() != descs.size()) return tree_error("Cycle in tree parents");

  const int old_row = row_index(m_selected);
  // Preserve the id when possible, otherwise the nearest surviving ancestor.
  int selection = -1;
  for (int old = m_selected; old >= 0;
       old = m_nodes[static_cast<std::size_t>(old)].parent) {
    const auto it = index.find(m_nodes[static_cast<std::size_t>(old)].id);
    if (it != index.end()) {
      selection = it->second;
      break;
    }
  }
  // A retained id may now have different parents. Keep it visible.
  if (selection >= 0)
    for (int p = nodes[static_cast<std::size_t>(selection)].parent; p >= 0;
         p = nodes[static_cast<std::size_t>(p)].parent)
      nodes[static_cast<std::size_t>(p)].expanded = true;

  std::vector<int> visible;
  for (int i = 0; i < count;) {
    visible.push_back(i);
    i = nodes[static_cast<std::size_t>(i)].expanded
            ? i + 1
            : nodes[static_cast<std::size_t>(i)].subtree_end;
  }
  if (selection < 0 && !visible.empty()) {
    const int row =
        std::clamp(old_row, 0, static_cast<int>(visible.size()) - 1);
    selection = visible[static_cast<std::size_t>(row)];
  }

  m_nodes = std::move(nodes);
  m_index = std::move(index);
  m_pipes = std::move(pipes);
  m_visible = std::move(visible);
  m_selected = selection;
  m_last_draw_visits = m_last_expand_visits = 0;
  ensure_visible();
  mark_dirty();
  return {};
}

auto TreeView::set_label(TreeNodeId id, std::string label)
    -> std::expected<void, ErrorEvent> {
  const int i = index_of(id);
  if (i < 0) return tree_error("Unknown tree node id");
  auto clean = Screen::sanitize(label);
  auto spills = Screen::prepare_spills(clean);
  auto& node = m_nodes[static_cast<std::size_t>(i)];
  node.label_width = detail::display_width(clean);
  node.label = std::move(clean);
  node.spills = std::move(spills);
  mark_dirty();
  return {};
}

auto TreeView::clear() -> void {
  m_nodes.clear();
  m_index.clear();
  m_pipes.clear();
  m_visible.clear();
  m_selected = -1;
  m_scroll = 0;
  m_last_draw_visits = m_last_expand_visits = 0;
  mark_dirty();
}

auto TreeView::index_of(TreeNodeId id) const noexcept -> int {
  const auto it = m_index.find(id);
  return it == m_index.end() ? -1 : it->second;
}

auto TreeView::row_index(int index) const noexcept -> int {
  const auto it = std::lower_bound(m_visible.begin(), m_visible.end(), index);
  return it != m_visible.end() && *it == index
             ? static_cast<int>(it - m_visible.begin())
             : -1;
}

auto TreeView::set_expanded(TreeNodeId id, bool expanded) -> bool {
  m_last_expand_visits = 0;
  const int index = index_of(id);
  if (index < 0 || !m_nodes[static_cast<std::size_t>(index)].has_children)
    return false;
  auto& node = m_nodes[static_cast<std::size_t>(index)];
  if (node.expanded == expanded) return true;
  const int row = row_index(index);
  if (row >= 0) {
    const auto first = m_visible.begin() + row + 1;
    if (expanded) {
      // Visit only descendants made visible by this expansion. A collapsed
      // child skips its entire subtree in one step.
      std::vector<int> added;
      for (int i = index + 1; i < node.subtree_end;) {
        ++m_last_expand_visits;
        added.push_back(i);
        i = m_nodes[static_cast<std::size_t>(i)].expanded
                ? i + 1
                : m_nodes[static_cast<std::size_t>(i)].subtree_end;
      }
      m_visible.insert(first, added.begin(), added.end());
    } else {
      const auto last =
          std::lower_bound(first, m_visible.end(), node.subtree_end);
      m_visible.erase(first, last);
      // The interval includes hidden descendants too; the invariant that
      // selection is visible means a selected descendant was just removed.
      if (m_selected > index && m_selected < node.subtree_end) {
        m_selected = index;
        ensure_visible();
      }
    }
  }
  node.expanded = expanded;
  set_scroll_offset(m_scroll);
  mark_dirty();
  return true;
}

auto TreeView::set_selected(std::optional<TreeNodeId> id) -> bool {
  if (!id) return m_visible.empty();
  const int index = index_of(*id);
  if (index < 0) return false;

  // Reveal with a single splice at the highest collapsed ancestor. The
  // descendants below it can be marked expanded while still hidden.
  int highest = -1;
  for (int p = m_nodes[static_cast<std::size_t>(index)].parent; p >= 0;
       p = m_nodes[static_cast<std::size_t>(p)].parent) {
    if (!m_nodes[static_cast<std::size_t>(p)].expanded) {
      if (highest >= 0)
        m_nodes[static_cast<std::size_t>(highest)].expanded = true;
      highest = p;
    }
  }
  if (highest >= 0)
    (void)set_expanded(m_nodes[static_cast<std::size_t>(highest)].id, true);

  m_selected = index;
  ensure_visible();
  mark_dirty();
  return true;
}

auto TreeView::selected() const noexcept -> std::optional<TreeNodeId> {
  if (m_selected < 0) return std::nullopt;
  return m_nodes[static_cast<std::size_t>(m_selected)].id;
}

auto TreeView::expanded(TreeNodeId id) const noexcept -> bool {
  const int i = index_of(id);
  return i >= 0 && m_nodes[static_cast<std::size_t>(i)].expanded;
}

auto TreeView::contains(TreeNodeId id) const noexcept -> bool {
  return index_of(id) >= 0;
}

auto TreeView::label(TreeNodeId id) const -> std::optional<std::string_view> {
  const int i = index_of(id);
  if (i < 0) return std::nullopt;
  return std::string_view{m_nodes[static_cast<std::size_t>(i)].label};
}

auto TreeView::visible_row_count() const noexcept -> int {
  return static_cast<int>(m_visible.size());
}

auto TreeView::row_of(TreeNodeId id) const noexcept -> std::optional<int> {
  const int row = row_index(index_of(id));
  if (row < 0) return std::nullopt;
  return row;
}

auto TreeView::node_at_row(int row) const noexcept
    -> std::optional<TreeNodeId> {
  if (row < 0 || row >= visible_row_count()) return std::nullopt;
  return m_nodes[static_cast<std::size_t>(
                     m_visible[static_cast<std::size_t>(row)])]
      .id;
}

auto TreeView::viewport() const noexcept -> ScrollbarViewport {
  const int total = visible_row_count();
  const int height = std::max(0, rect().h);
  // clamp_offset preserves the old offset for a zero-height layout; the
  // exported triple must still be valid for a standalone Scrollbar.
  const int offset = std::clamp(detail::clamp_offset(m_scroll, total, height),
                                0, std::max(0, total - height));
  return {total, offset, height};
}

auto TreeView::set_scroll_offset(int offset) -> void {
  const auto v = viewport();
  m_scroll = std::clamp(detail::clamp_offset(offset, v.total, v.visible), 0,
                        std::max(0, v.total - v.visible));
  mark_dirty();
}

auto TreeView::ensure_visible() -> void {
  const auto v = viewport();
  m_scroll =
      detail::clamp_scroll(v.offset, row_index(m_selected), v.total, v.visible);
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

auto TreeView::set_marker_enabled(bool on) -> void {
  m_marker_enabled = on;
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

auto TreeView::scrollbar_visible() const noexcept -> bool {
  const Rect r = rect();
  return r.w > 1 && r.h > 0 && visible_row_count() > r.h;
}

auto TreeView::row_layout(const Node& node) const noexcept -> RowLayout {
  const int width = rect().w > 1 ? rect().w - 1 : std::max(0, rect().w);
  // Like ListWidget, reserve the scrollbar column regardless of overflow.
  // Drop chrome before losing the last label column.
  const int gutter =
      m_marker_enabled && width > 0
          ? detail::gutter_cols(mark_glyphs(m_style).selector, width, 1)
          : 0;
  const int room = width - gutter;
  if (room < 2) return {gutter, -1, -1, gutter, width};
  const int indent = std::min(node.depth * m_indent, room - 2);
  const int expander = gutter + indent;
  const int branch = indent > 0 ? expander - std::min(m_indent, indent) : -1;
  return {gutter, branch, expander, expander + 1, width};
}

auto TreeView::draw(Screen& screen) -> void {
  m_last_draw_visits = 0;
  m_scroll = viewport().offset;
  const Rect r = rect();
  const Rect clip = r.intersect({0, 0, screen.cols(), screen.rows()});
  if (clip.empty()) {
    clear_dirty();
    return;
  }

  screen.fill_rect(r.x, r.y, r.w, r.h, m_fg, m_bg);
  const auto glyphs = tree_glyphs(m_style);
  for (int y = clip.y; y < clip.y + clip.h; ++y) {
    const int row = m_scroll + (y - r.y);
    if (row >= visible_row_count()) break;
    ++m_last_draw_visits;
    const int i = m_visible[static_cast<std::size_t>(row)];
    const auto& node = m_nodes[static_cast<std::size_t>(i)];
    const bool chosen = i == m_selected;
    const Rgb fg = chosen ? m_selected_fg : m_fg;
    const Rgb bg = chosen ? m_selected_bg : m_bg;
    const Attr attrs =
        chosen && focused() && theme_snapshot() ? Attr::Bold : Attr::None;
    if (chosen) screen.fill_rect(r.x, y, r.w, 1, fg, bg, attrs);

    const auto layout = row_layout(node);
    const auto paint = [&](int col, std::string_view text) {
      const auto x = std::int64_t{r.x} + col;
      if (x < screen.cols())
        screen.write_text(static_cast<int>(x), y, text, fg, bg, attrs);
    };
    if (chosen && layout.gutter > 0) paint(0, mark_glyphs(m_style).selector);

    if (layout.branch >= 0) {
      // Keep the deepest fitting levels when indentation is clamped.
      // Each path entry is a pipe, not an ancestor node lookup.
      for (int p = node.ancestor_pipes; p >= 0;
           p = m_pipes[static_cast<std::size_t>(p)].previous) {
        const int distance =
            node.depth - 1 - m_pipes[static_cast<std::size_t>(p)].column_level;
        const int col = layout.branch - distance * m_indent;
        if (col < layout.gutter) break;
        paint(col, glyphs.pipe);
      }
      paint(layout.branch,
            detail::truncate_to_width(node.has_next_sibling ? glyphs.tee
                                                            : glyphs.elbow,
                                      layout.expander - layout.branch));
    }
    if (layout.expander >= 0)
      paint(layout.expander, !node.has_children ? glyphs.leaf
                             : node.expanded    ? glyphs.expanded
                                                : glyphs.collapsed);

    const int budget = layout.width - layout.label;
    if (budget > 0) {
      const std::string_view label = node.label;
      const auto text = node.label_width <= budget
                            ? label
                            : detail::truncate_to_width(label, budget);
      const auto x = std::int64_t{r.x} + layout.label;
      if (x < screen.cols())
        screen.write_prepared_text(static_cast<int>(x), y, text, fg, bg, attrs,
                                   node.spills);
    }
  }

  const auto track_x = std::int64_t{r.x} + r.w - 1;
  if (scrollbar_visible() && track_x <= std::numeric_limits<int>::max())
    detail::draw_scrollbar(
        screen, {static_cast<int>(track_x), r.y, 1, r.h}, visible_row_count(),
        m_scroll, r.h, scrollbar_glyphs(m_style), m_track_fg, m_thumb_fg, m_bg);
  clear_dirty();
}

auto TreeView::user_select(int row) -> void {
  row = std::clamp(row, 0, visible_row_count() - 1);
  const int next = m_visible[static_cast<std::size_t>(row)];
  const bool changed = next != m_selected;
  m_selected = next;
  ensure_visible();
  mark_dirty();
  if (changed)
    detail::invoke_copy(m_on_selection_change,
                        TreeNodeId{m_nodes[static_cast<std::size_t>(next)].id});
}

auto TreeView::user_toggle(TreeNodeId id) -> void {
  const bool next = !expanded(id);
  if (set_expanded(id, next))
    detail::invoke_copy(m_on_expanded_change, id, next);
}

auto TreeView::on_event(const Event& ev) -> bool {
  if (const auto* key = std::get_if<KeyEvent>(&ev)) {
    if (m_selected < 0 || key->action == KeyAction::Release || key->ctrl ||
        key->alt)
      return false;
    const int row = row_index(m_selected);
    const auto& node = m_nodes[static_cast<std::size_t>(m_selected)];
    const int page = std::clamp(rect().h, 1, visible_row_count());
    // Callback dispatch is terminal in every branch: a callback may clear,
    // replace or destroy the widget, so don't inspect members afterwards.
    switch (key->key) {
      case Key::Up: user_select(row - 1); return true;
      case Key::Down: user_select(row + 1); return true;
      case Key::PageUp: user_select(row - page); return true;
      case Key::PageDown: user_select(row + page); return true;
      case Key::Home: user_select(0); return true;
      case Key::End: user_select(visible_row_count() - 1); return true;
      case Key::Right:
        if (node.has_children && !node.expanded)
          user_toggle(node.id);
        else if (node.expanded && m_selected + 1 < node.subtree_end)
          user_select(row + 1);
        return true;
      case Key::Left:
        if (node.expanded)
          user_toggle(node.id);
        else if (node.parent >= 0)
          user_select(row_index(node.parent));
        return true;
      case Key::Enter:
        detail::invoke_copy(m_on_select, TreeNodeId{node.id});
        return true;
      case Key::Char:
        if (key->ch != U' ') return false;
        user_toggle(node.id);
        return true;
      default: return false;
    }
  }

  const auto* mouse = std::get_if<MouseEvent>(&ev);
  const Rect r = rect();
  if (!mouse || !r.contains(mouse->x, mouse->y)) return false;
  const auto v = viewport();
  if (mouse->scroll_up || mouse->scroll_down) {
    set_scroll_offset(v.offset + detail::wheel_delta(mouse->scroll_up));
    return true;
  }
  if (mouse->action() != MouseAction::Press || mouse->button != 0) return false;

  const int relative_y = mouse->y - r.y;
  const int relative_x = mouse->x - r.x;
  if (scrollbar_visible() && relative_x == r.w - 1) {
    const auto [top, length] =
        detail::thumb_window(r.h, v.total, v.offset, v.visible);
    const int page = std::min(r.h, v.total);
    if (relative_y < top)
      set_scroll_offset(v.offset - page);
    else if (relative_y >= top + length)
      set_scroll_offset(v.offset + page);
    return true;
  }

  const int row = detail::row_item_at(r, 0, v.offset, v.total, mouse->y);
  if (row >= 0) {
    const auto& node = m_nodes[static_cast<std::size_t>(
        m_visible[static_cast<std::size_t>(row)])];
    if (node.has_children && relative_x == row_layout(node).expander)
      user_toggle(node.id);
    else
      user_select(row);
  }
  return true;
}

} // namespace termforge
