# TreeView

Include `<termforge/widgets/tree_view.hpp>` and link `termforge::lib`.
`TreeView` displays an owned hierarchy with one selected row. Set its geometry,
draw it in the normal render pass, and route focused keys and pointer events
to it. The `termforge_example_tree_view` target runs a deterministic hierarchy.

```cpp
termforge::TreeView tree;
if (auto loaded = tree.set_nodes({
        {10, termforge::kTreeRoot, "Project"},
        {11, 10, "Source"},
        {12, 10, "Documentation"},
    }); !loaded) {
  return loaded.error();
}
tree.set_geometry({2, 1, 30, 8});
tree.set_expanded(10, true);
tree.set_selected(11);
tree.on_select([](termforge::TreeNodeId id) { open_node(id); });
tree.draw(screen);
```

## Nodes and selection

Choose stable, nonzero `TreeNodeId` values. Use `kTreeRoot` as the parent
of a top-level node. Descriptors can appear before their parents. Roots
and siblings keep their relative descriptor order. `set_nodes()` validates
the entire replacement before changing the tree. A reserved or duplicate id,
missing parent, parent cycle, or count above `TreeView::kMaxNodes` returns
a warning and leaves the previous tree intact.

Labels are sanitized when stored, including by `set_label()`. The view returned
by `label()` borrows that sanitized text until the corresponding label changes
or the tree is replaced, cleared or destroyed. `has_children` is a descriptor
hint reserved for lazy loading in #424. Expanders and visible descendants in
this version depend on loaded children.

`row_of()` and `node_at_row()` address the zero-based visible preorder, including
rows outside the current viewport. A nonempty tree always has a selection.
`set_selected(id)` opens its ancestors and scrolls it into view. Passing
`std::nullopt` succeeds when the tree is empty. Collapsing an ancestor selects
that ancestor. Replacement preserves the selected id when possible, then tries
its nearest surviving ancestor. Replacement reveals the surviving selection
if it moves under a closed branch. If neither survives, selection stays at
the old visible row position or moves to the last available row. Expansion
follows surviving branch ids. `clear()` resets the content, selection and offset.

## Input and scrolling

Up, Down, Page Up, Page Down, Home and End move the selection. Right opens a
branch or moves to its first child. Left closes an open branch or moves to its
parent. Space toggles a branch. Enter activates the selection through
`on_select()`. A left press on a row selects it, and a press on its expander
toggles that branch. Selection moves and expansion gestures have their own
callbacks. Programmatic changes and automatic selection repair are silent.
Each gesture dispatches at most one callback after the state change, with
the node id passed by value. A callback can replace or clear the tree,
change its callback, or destroy the widget.

The wheel and the built-in scrollbar move the view independently of selection.
Clicking above or below its thumb pages the view. The rightmost column stays
reserved when there is room for a label beside it. To mirror the view in an
application-owned `Scrollbar`, pass `tree.viewport()` to `set_viewport()`
and use `bar.on_change([&](int offset) { tree.set_scroll_offset(offset); })`.
Refresh the mirrored viewport after tree content, geometry or offset changes.

## Appearance

TreeView uses the ListWidget content, selection and scrollbar theme roles.
Explicit colors and style take precedence over the widget theme. The
selection marker stays visible without color wherever its gutter fits.
`set_marker_enabled(false)` reclaims that gutter. `BorderStyle::Ascii`
uses 7-bit chrome, including the marker, branches and expanders.
`set_indent()` clamps to one through eight columns per level. Narrow rows
drop outer branch lanes as needed to keep a column available for the label.
Labels clip by display columns and preserve complete graphemes through
the normal Screen text path.

## Draw allocations

`TreeView::draw(Screen&)` visits only rows in the visible viewport. Drawing
uses no heap allocations for graphemes that fit in the Screen's inline cell
storage. A longer grapheme can allocate through the Screen's existing spill
storage so its full text and display width are preserved. The preparation
contract for moving those allocations out of drawing is tracked in #448.
