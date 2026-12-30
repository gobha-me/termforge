# Tooltip

Include `<termforge/widgets/tooltip.hpp>` and link `termforge::lib`.
`Tooltip` is passive, single-line help for a control. Run
`./build/examples/termforge_example_tooltip` and hover Reset or Tab to Reset
and press F1. Enter still activates the focused button, Escape dismisses help,
and q quits the counter.

## Interaction

- Hover needs buttonless motion. In an App, opt into
  `set_mouse_mode(MouseMode::Motion)` and forward moves both inside and outside
  the anchor to `observe(event, now_steady())`. Entry into the visible anchor
  starts a 500 ms delay, followed by a four-second display window. Movement
  within the anchor keeps the original deadline. Leaving cancels hover.
  After expiry or dismissal, leave and re-enter to start another hover.
- An unmodified F1 press opens help immediately for the visible, focused
  anchor. Pressing F1 again keeps it open. Keyboard help stays open when the
  pointer leaves or the hover deadline passes and closes when the anchor loses
  focus. A plain Escape press or any mouse press, release, drag, or wheel
  event dismisses either kind of help.
- The tooltip is outside the tab order and mouse hit-testing. Forward each
  event to `observe` and then run normal App and widget routing for the same
  event, including F1 and Escape. If your App uses its default Escape-to-quit
  binding, that binding still runs. Your App decides which control is the
  current hover target when controls overlap.

## Wiring and lifetime

In `on_render`, draw the regular UI, pass the control's visible bounds to
`set_anchor`, and draw the tooltip last in the cell pass. Repaint the
underlying cells on each render so dismissal or movement reveals the current
content. `rect()` reports the last painted popup bounds, or empty after a
draw with no popup. The first layout establishes the viewport for input.

Use `set_anchor_focused` after focus changes, including changes made by
callbacks or outside event routing. Advance the tooltip with
`update(now_steady())` from the App's continuous loop, including on frames
without new input. Demand-mode applications must drive updates and request
renders at the hover deadlines if they want hover while idle. Both operations
use the same monotonic clock, including during synthetic-clock replay.

The App owns the tooltip. It holds a sanitized copy of its text and the
anchor rectangle by value. `observe`, `update`, and `draw` invoke no
callbacks. Forward observations before routing to handlers that might
destroy or replace the tooltip, then use the current objects for any further
work. Call `reset_transient()` whenever the App replaces the anchor control,
including replacements at a different position or size. Also reset when
hiding its UI or switching to a modal surface. During ordinary relayout, pass
the same control's new bounds to `set_anchor` so open keyboard help follows
the control while it stays focused and visible. An anchor move or resize
event cancels hover.

## Placement and text

The popup is at most 48 columns wide, including its border. It aligns to the
visible anchor's left edge and shifts left as needed at the right screen edge.
It prefers a three-row frame below the anchor, then above. When the frame
cannot fit, it tries one plain text row below, then above. It leaves the anchor
uncovered. Empty or fully offscreen anchors and screens with no space for a
visible glyph outside the anchor draw no popup.

The text sanitizer strips terminal controls before measuring. The popup
fits a prefix by display columns and keeps wide glyphs whole. Use short
descriptions so the important words fit even on narrow screens. The theme
supplies the border family and popup surface colors. `set_style(BorderStyle::Ascii)`
selects ASCII border glyphs, including on a colorless driver. Supply ASCII
help text when the terminal needs an entirely ASCII result.
