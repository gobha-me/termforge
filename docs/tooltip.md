# Tooltip

`Tooltip` is a passive, short, single-line cell help widget. It owns its
sanitized text and hover timing, not an anchor widget, app, or callback.
It doesn't use App's modal/overlay stack and can't take keyboard focus or
intercept mouse hits. Use it with any application-owned control.

The [counter example](../examples/tooltip.cpp) attaches help to the Add
button. Tab to Add to see its help immediately, or hover over it while Reset
has focus. Enter/Space, mouse clicks, and Tab still operate the normal
controls; Escape still reaches the app.

## Integration

- Use `set_geometry(anchor.rect())` after laying out the anchor. This is
  the anchor rectangle, **not** the painted popup bounds.
- Mirror the anchor's keyboard focus by calling
  `set_focused(ring.current() == &anchor)`. Do not add the Tooltip to the
  FocusRing. Focus alone is sufficient, including on a mouseless terminal.
- For hover, opt into `App::set_mouse_mode(MouseMode::Motion)` and pass
  events directly to `tooltip.on_event(ev)` before normal dispatch. All
  events return false. The tooltip's `hit_test()` always returns false, so
  using `route_mouse` to deliver its hover events would miss them, including
  motion away from the anchor.
- Forward `on_tick(dt)` even while the tooltip is hidden. A dwell of
  500ms of delivered positive finite tick time opens the help; subsequent
  movement within unchanged anchor geometry does not restart that dwell.
  `set_hover_delay` accepts milliseconds clamped to 0–5000 inclusive.
  Zero shows help on the first move; negative/non-finite tick deltas do
  not advance dwell; stored elapsed time saturates at 5 seconds.
- Motion outside the anchor, any button/drag/release/wheel event, resize,
  changed anchor geometry, or `reset_transient()` cancels hover and
  requires a fresh move to begin again. Focus help remains independent:
  losing focus hides the help unless hover is ready. Resetting hover
  does not change the anchor's mirrored focus. Keys have no special
  meaning to the tooltip itself.
- Draw the normal cell content first, then `tooltip.draw(screen)`.
  Repaint the underlying content on every rendered frame, including when
  help disappears or moves; Tooltip does not save/restore a backdrop.
  In demand mode, keep requesting frames while `hover_pending()` is true
  so the loop does not sleep before the timer expires. After forwarding a
  tick, request a render if `hover_pending() || dirty()`; also invalidate
  for focus/layout or underlying-content changes as usual.

When an anchor is hidden, removed or covered by a real modal or another
popup, the app should omit drawing the tooltip and clear its transient
hover; set its mirrored focus to false if the anchor is no longer focused.
No references to the anchor survive any of these operations. On an
occluded anchor, do not forward hover observations until it is exposed.
The app chooses the stacking order if several tooltips are eligible.
This is cell-layer help, not a way to cover above-text pixel images.

## Placement and presentation

A fully offscreen or empty anchor produces no drawing. For a partially
visible anchor use its intersection with the screen, prefer the row
immediately below it, or the row above if below is not available. If
neither row is available, do not paint over the anchor. The help line is
left-aligned with that clipped anchor where possible and shifted left
to fit the screen. The popup never extends outside the grid.

The text is sanitized with the ordinary UI-label Strip policy, and fits
into at most 80 columns, including ASCII brackets. Long text is clipped
by display width without splitting a UTF-8 code point or a wide glyph.
On grids narrower than four columns, drop the brackets to prioritize
text; if no positive-width prefix fits, paint nothing. Empty or
control-only labels have no visible popup. Theme surface colors apply
when supplied, but the brackets and help text do not rely on color or
Unicode box-drawing support. The caller's Unicode text is preserved,
rather than transliterated on ASCII terminals.
