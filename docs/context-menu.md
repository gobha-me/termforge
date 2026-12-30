# ContextMenu

`ContextMenu` is an application-owned popup for actions on a selection or a
pointer target. Include `<termforge/widgets/context_menu.hpp>` and configure
it with `ContextMenu::Item` rows. Each row has a `label`, an `action`, and an
`enabled` flag that defaults to `true`.

```cpp
ContextMenu menu;
menu.set_items({
    {"Open", [this] { open_selected(); }},
    {"Delete", [this] { delete_selected(); }, can_delete},
});
menu.open_at(x, y);
```

Coordinates are zero-based screen cells. Bind a key in the application's
normal keyboard path and supply the selected object's position. A secondary
pointer press can call the same method with the pointer coordinates. Call
`menu.on_event(event)` before ordinary focus or mouse routing and stop when it
returns true. Offer it outside presses and resize events too. Draw the menu
after the underlying widgets each frame. The application continues to own
focus, and repaints the background when the menu closes. In a demand-rendered
app, request a render for programmatic changes made outside event handling.

Up/Down and Home/End move the highlight without wrapping. Navigation repeats
are supported. Enter activates and Escape dismisses on a key press. Unrelated
keys, modified keys, key releases, and non-input events can continue through
the ordinary event path. Inside the popup, pointer motion highlights rows,
left press activates, and the vertical wheel scrolls the window. Other
pointer reports inside are consumed. A press outside dismisses and consumes
that press. Other pointer reports outside continue through ordinary routing.

The popup shifts its top-left cell to fit the screen and uses a scrolling
window when there are more rows than the screen can show. It sanitizes
labels before measuring and clips by terminal columns without splitting a
double-width character at the edge.
`rect()` and pointer hits reflect the last draw. A fresh showing, a resize,
or a zero-cell screen clears the hit target until a drawable frame. Enter
also needs a drawable frame. An outside press can dismiss before that
frame. `set_items` closes the current showing and `open_at` starts at the
first row. Empty lists stay closed.

Disabled rows remain visible and navigable. Enter or a click on one leaves
the popup open and does not call its action. Disabled rows use `-` and a
highlighted disabled row uses `x`, so both states survive colorless output.
Use `set_style(BorderStyle::Ascii)` for seven-bit chrome and supply ASCII
labels if the entire menu needs to be seven-bit. An enabled item with an
empty callback simply closes the menu.

Activation copies the selected callback and clears the showing before calling
it. A callback may replace the items, reopen the same menu, or destroy it.
An event handler that allows destruction must treat a consumed event as the
end of that dispatch and keep any application-owned routing references valid.

Run `./build/examples/termforge_example_context_menu` for a task list with
working completion and reopen actions. Use F2 on the selected task or
right-click a task to open its menu.
