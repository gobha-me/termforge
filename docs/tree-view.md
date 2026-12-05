# TreeView

`termforge/widgets/tree_view.hpp` provides a single-selection, scrollable
hierarchy. The application supplies stable, nonzero ids and owns the source
data; TreeView owns copied, sanitized labels and structure. It does not query
the filesystem or call a model during rendering.

```cpp
termforge::TreeView tree;
auto result = tree.set_nodes({
    {1, termforge::kTreeRoot, "Project"},
    {2, 1, "Source"},
    {3, 2, "main.cpp"},
    {4, 1, "Documentation"},
});
if (!result) {
  // Handle result.error().
} else {
  tree.set_expanded(1, true);
  tree.set_selected(3); // reveals Source and its ancestors
}
```

## Data and state

Parents may occur anywhere in the input. Root id zero is implicit; siblings
are ordered as they occur in the descriptors. `set_nodes` refuses a zero
node id, duplicate id, missing parent, cycle (including self-parent), or more
than `TreeView::kMaxNodes` descriptors, without changing the previous tree.
`set_label` refuses unknown ids. Both setters return
`std::expected<void, ErrorEvent>`. Labels are sanitized on storage; the
`label(id)` query returns a borrowed view of that sanitized copy.

Nodes with loaded children can expand. An advertised but unloaded
`has_children` branch can expand to an empty branch; this core widget does
not request or populate lazy children. Initially branches are collapsed.
Replacing the nodes preserves expansion of surviving branch ids. Selection
survives by id, revealing ancestors if necessary; if the id is removed, the
nearest surviving ancestor wins, then the row at the previous selection's
position (or the last row). Collapsing a selected node's ancestor selects that
ancestor. Empty trees have no selection; otherwise selection always names a
visible node.

`row_of(id)` and `node_at_row(row)` return optional values, with zero-based
rows in the visible preorder, independent of the scroll offset.
`contains(id)` also finds collapsed descendants.

## Interaction

- Up/Down, PageUp/PageDown and Home/End move selection.
- Right expands a collapsed branch, or moves to its first loaded child.
  Left collapses an expanded branch, or moves to its parent.
- Space toggles expansion; Enter activates the selection.
- Clicking an expander toggles it; clicking elsewhere on a row selects it.
  Wheel and scrollbar-track presses move the viewport without selecting a row.

`on_select` is activation, `on_selection_change` reports a user move to a
different node, and `on_expanded_change` reports a user toggle. Each callback
receives the stable id (and the new expansion state for the last callback).
Programmatic changes and selection repairs are silent. Callbacks may replace,
clear or destroy the widget; the event dispatch does not access it afterward.

## Presentation and scrolling

As with ListWidget, the theme supplies content, selection, muted and accent
roles, while explicit colour and style setters override those roles. A
selection marker is enabled by default, including when the driver discards
colour. `set_style(BorderStyle::Ascii)` uses only ASCII chrome.
`set_indent` controls indentation in columns (default 2, clamped to 1–8).
Deep indentation and narrow layouts give up chrome before the last label
column. Labels are truncated on display-column boundaries.

The rightmost column is reserved for the built-in scrollbar when the widget
is at least two columns wide. The scrollbar is painted only on overflow.
`viewport()` returns the current total visible rows, clamped offset and
viewport height; the application can also mirror it into a standalone
[Scrollbar](scrollbar.md) and return that bar's offset with
`set_scroll_offset`.

```cpp
termforge::Scrollbar bar;
// Update after laying out TreeView and whenever the viewport changes:
auto viewport = bar.set_viewport(tree.viewport());
// Handle viewport.error() if needed.
bar.on_change([&tree](int offset) { tree.set_scroll_offset(offset); });
```

The widget stores a preorder index and splices the visible row vector on
expand/collapse. It does not walk hidden descendants to paint or expand a
collapsed child. Drawing uses cached label widths and creates no temporary
strings or row containers. As with other widgets, Screen itself may allocate
storage for graphemes exceeding its inline cell representation.

See `examples/tree_view.cpp` for a keyboard/mouse demo.
