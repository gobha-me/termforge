# Modal overlays

How TermForge puts a dialog on top of an app, and why it is a routing
mechanism in `App` rather than a widget that draws itself late.

## The problem

A confirm dialog is a routing problem before it is a widget problem. Two
things must be true while it is up, and neither is a property of the dialog:

1. It draws **last** — after every widget the app drew, or it is not on top.
2. It receives **all** input — every key and every click, including the ones
   that land outside it, or the app underneath keeps reacting to a UI the user
   can no longer see.

Before this, `App` could do neither. It has no widget storage: `on_render` is
pure virtual and the subclass draws everything in whatever order it likes.
`examples/widgets_reference.cpp` hand-rolls the pattern for its menu dropdown — draw
the MenuBar last, list it last in `route_mouse`, and check for a click-away in
`on_event` — which works for one widget and does not compose.

Worse, `pump_input` called the **virtual** `on_event` directly. A subclass
that ends its handler with `App::on_event(ev)` — which is how an app inherits
the default ESC/Ctrl+C quit — would quit on the very Escape that was meant to
cancel the dialog. There was no place to stand between the event pump and the
subclass.

## Rejected alternatives

**A. A widget tree owned by App.** Give `App` a root container, let it hold
children, and put overlays in a z-ordered list beside them. This is what most
frameworks do, and it is a much bigger change than the problem calls for: it
would replace the "widgets are value members of your App subclass, laid out by
hand in `on_render`" model that every existing example and test is written
against, in service of one feature. Rejected as out of proportion.

**B. A `close_requested()` flag that App polls.** The dialog sets a bit; the
loop notices and pops it. It avoids a callback, but it needs a new virtual on
`Widget` (which then carries an overlay concept every widget pays for) and it
defers the close by a frame — long enough for the dialog to receive one more
event after it decided it was done. Rejected.

**C. Owning overlays (`unique_ptr`).** `push_overlay(std::make_unique<...>)`
reads nicely and removes the lifetime footgun. It also makes `pop_overlay()`
**destroy** the dialog — and the place `pop_overlay()` is called from is
almost always inside that dialog's own button callback, i.e. inside a
`std::function` that the dialog owns, with the dialog's `on_event` frame still
live. That is a use-after-free waiting for the first app to hit it (and
`Button` does not copy its callback before invoking it, so the window is
real). Non-owning storage makes the dangerous ordering impossible: a pop drops
a pointer and nothing else. Rejected in favor of the footgun we can document.

## The design

```cpp
enum class Backdrop { None, Dim, Fill };
struct OverlayOptions {
  Backdrop backdrop{Backdrop::Dim};
  bool dismiss_on_click_outside{false};
};

app.push_overlay(dialog, {});   // non-owning; the app still owns `dialog`
app.pop_overlay();
```

**Draw order.** `run()` calls `render_overlays(screen)` between `on_render`
and `present`. It walks the stack bottom-up: apply the entry's backdrop, then
`draw()`. Overlays are a *layer*, not a fourth exception to the immediate-mode
contract in `widget.hpp` — an overlay still fully repaints its own `rect()`
every frame. What makes the layer beneath irrelevant is the backdrop.

**Event capture.** One non-virtual funnel, `App::dispatch_event`, now sits
between the pump and `on_event`, and every event goes through it:

| event | empty stack | overlay up |
| --- | --- | --- |
| key, paste | `on_event` | top overlay only |
| mouse, inside `hit_test` | `on_event` | top overlay only |
| mouse, outside | `on_event` | swallowed (press may dismiss, opt-in) |
| resize, image invalidation, error | `on_event` | `on_event` |
| Ctrl+C | `on_event` | `on_event` |

Resize, image invalidation, and error are deliberately never captured. The app
still owns the layout and direct resident-image handles underneath — it must
re-lay or re-pin them — and silently eating an `ErrorEvent` would break the
"degradation is an event" contract in AGENTS.md.

Ctrl+C is the break-glass. Raw mode turned it from a signal into an ordinary
key, so if an overlay could swallow it, an app whose dialog has no wired close
path — or an app that pushed a plain `Widget`, which has no concept of closing
at all — could only be killed from another terminal. No dialog wants Ctrl+C.

Every *other* declined key is dropped. Capture is total: an overlay's return
value is ignored, because a key that fell through would reach
`App::on_event`'s default and quit on the Escape that was meant to cancel.

**A dialog is not dismissed before it has been drawn.** A dialog sizes itself
from the `Screen`, which it only sees in `draw()`, so one pushed mid-dispatch
still has a zero `rect()` and every point is "outside" it. `dismiss_on_click_outside`
therefore ignores presses until the overlay has a real rect.

**The Screen is restored after composition.** Each rendered frame with an
overlay snapshots the app's cells once, after `on_render` and before any overlay
applies a backdrop or draws. The snapshot owns the cell text, including spilled
graphemes. App restores the cells after the renderer queues the composed frame.
The next `on_render` sees the app's original text and styling. Popping the last
overlay repaints the exposed cells even when the app leaves them untouched.

**Re-entrancy.** `pop_overlay()` from inside an overlay's own handler is the
normal case, not an edge case, so it is safe by construction: `dispatch_event`
copies the widget pointer and options out of the vector before dispatching and
never touches the stack again; the draw pass indexes with a fresh `size()`
each turn; and non-owning storage means a pop cannot destroy a live frame.

**Overlays are not ticked.** The stack is a draw and dispatch order, not
ownership, so `Widget::on_tick` reaches a dialog only if the app forwards it —
`tick_widgets(dt, {&m_confirm})`, from the app's own `on_tick`. `Dialog`
forwards from there to its children, which is how a control inside a dialog
animates (#69). Forward one only while the dialog is up, and only if it holds
something that animates: the three standard dialogs hold Buttons and
TextInputs, and need no ticks at all.

**Closing.** `widgets/` must not include `core/app.hpp`, so a dialog cannot
pop itself. It calls `on_close`, and the app decides what that means:

```cpp
m_confirm.on_close([this] { pop_overlay(); });
push_overlay(m_confirm);
```

A dialog fires its result **after** closing, so a callback that raises a
follow-up dialog leaves that one on top instead of having it popped along with
its parent.

A result fires at most once **per showing**, and a showing begins at `draw()`.
That is not arbitrary: a dialog that reported a result closed and was popped,
so the next frame that draws it is necessarily a new push. Latching forever
instead would make an app that holds its dialogs as members — the documented
way to hold them — get exactly one use out of each, and then a modal that
swallows every key and cannot be dismissed.

That boundary is also where a `Dialog` calls `Widget::reset_transient()` on
every child, dropping visual feedback that outlived the moment it was feedback
for: a press flash, an animation phase, an open dropdown (#122). It is what
makes a re-shown dialog correct no matter what the app forwards — a dialog
button closes its dialog on activation, so its flash is armed and the overlay
popped in the same dispatch and never renders at all. Before #122 that flash
survived into the next showing unless the app kept ticking a dialog that was no
longer pushed. The hook fires **before** `on_show()`, and resets only visual
state: never text, a value, a selection or a scroll offset.

## Choice dialogs

`ChoiceDialog` is the Layer-3 composition for one-of, many-of and optional
free-form questions. It owns the existing `RadioGroup`/`Checkbox`, `TextInput`
and button controls rather than introducing a second form-control model:

```cpp
ChoiceDialog choice{"Rendering", "Choose up to two:", ChoiceMode::Multiple};
choice.set_choices({
    {"Kitty", "Native terminal graphics."},
    {"ANSI", "Portable truecolor half-blocks."},
});
choice.set_other_enabled(true);
choice.set_other_placeholder("Another preference");
choice.set_selection_limits(1, 2);
choice.on_close([this] { pop_overlay(); });
choice.on_result([](std::optional<ChoiceResult> result) {
  if (!result) return;  // cancellation
  // result->selected_indices addresses the configured choices by index.
  // result->other is engaged only when the Other row was selected.
});
```

Cancellation is `std::nullopt`; a submitted empty multiple-choice result is an
engaged `ChoiceResult` with no indices. Single mode always requires one row.
Multiple mode defaults to zero-or-more and may set a minimum and maximum; an
invalid submit stays open and paints the validation message inside the panel.
Selecting Other reveals and focuses its field, and submitting a selected but
empty Other answer is likewise rejected.

Choice labels and descriptions are sanitized when configured and results use
indices, so duplicate labels remain distinct and applications retain ownership
of stable ids. Replacing the list preserves selections whose indices still
exist and drops stale ones. A re-shown dialog preserves selection and Other
text; call the setters before pushing it when a new question needs new defaults.
Descriptions share one compact detail row for the currently selected/focused
choice, while the choice list scrolls to keep keyboard focus visible.

## Choice wizards

`ChoiceWizardDialog` composes several bounded choice pages into one modal. Each
page has its own title, body, single/multiple mode, choices, limits and optional
Other field. Back preserves the current draft without validating it; Next and
the final Submit validate before moving. Cancel is always distinct from an
answered wizard.

```cpp
ChoiceWizardPage interface_page;
interface_page.title = "Interface";
interface_page.text = "Choose one or more features:";
interface_page.mode = ChoiceMode::Multiple;
interface_page.choices = {
    {"Mouse", "Enable pointer interaction."},
    {"Animations", "Keep motion and progress feedback."},
};
interface_page.minimum_selected = 1;

ChoiceWizardPage output_page;
output_page.title = "Output";
output_page.text = "Choose the preferred presentation:";
output_page.choices = {{"Compact", "Use the smallest layout."},
                       {"Detailed", "Show supporting context."}};
output_page.other_enabled = true;
output_page.other_placeholder = "Another presentation style";

ChoiceWizardDialog wizard;
if (!wizard.set_pages({interface_page, output_page})) {
  // Empty pages, max < min, or an invalid initial-page index.
}
wizard.on_close([this] { pop_overlay(); });
wizard.on_result([](std::optional<ChoiceWizardResult> result) {
  if (!result) return; // cancellation
  // result->pages[i] is the ChoiceResult for configured page i.
});
```

`set_pages(pages, initial_page)` is atomic. It rejects an empty vector, an
out-of-range initial page, or any page whose maximum is below its minimum.
Choice indices are normalized exactly like `ChoiceDialog`: stale
and duplicate indices are dropped, single mode keeps the first valid index,
and otherwise selects its first ordinary choice when one exists. Other counts
toward selection limits and a selected empty Other remains invalid.

Page navigation changes neither the overlay nor the showing boundary. Only
Cancel and final Submit close and report, so an application receives exactly
one terminal callback per showing. Re-showing preserves the current page and
all page answers; call `set_pages` before pushing to start a new wizard.

## Interaction with pixel regions

This is the one place the two mechanisms genuinely fight (see
`pixel-regions.md`). Images are emitted **after** the cell diff, so a kitty
image collected during `on_render` would paint straight over a dialog drawn on
top of it. Collecting a region also blanks the Screen cells it covers, so
merely filtering out the regions that intersect the dialog would punch a hole
in the backdrop instead.

So while an overlay is up, `render_pixel_regions` is a no-op: the app's images
are skipped and the widget's own cell fallback — already in the Screen from
`draw()` — is what gets dimmed or filled. The **top** overlay may still use
pixel regions; `render_overlays` collects them after it draws, so its images
flush last and land above everything.

`App::on_pixels` (#191) is suppressed on the same rule, and the *reason* is
worth separating from the rule. Only the first half above applies to it: a
direct `draw_pinned` touches no Screen cell, so nothing gets blanked and nothing
would be holed. It is suppressed because images are emitted after the cell diff
and would paint through the dialog, and because an app drawing through **both**
paths must not keep half its images and lose the other half — a split-brain
frame is worse than either uniform answer. The standing rule is that only the
topmost thing puts pixels on screen, and `on_pixels` is not the topmost thing.

One consequence in the app's favour: a placement you stop drawing is retired on
that frame's own boundary, so a pinned sprite goes away **with** the dialog that
covered it rather than a frame behind it. If your app wants its sprites to keep
drawing behind a `Backdrop::None` toast, that is the coarse-guard cost described
below, and `modal()` is what you check.

The guard is deliberately coarse — it keys off *any* overlay being up, not off
actual overlap. A small `Backdrop::None` toast in a corner therefore drops the
app's images to their cell fallback for as long as it is visible, even though
it covers none of them. That is the honest cost of the simple rule; refining it
to a per-region intersection test is worth doing if a real app hits it.

## The honest tradeoffs

- **`Dim` is arithmetic, not alpha.** It halves each channel of every cell. A
  terminal cell has no alpha channel, and faking one means guessing at the
  emulator's blend. Halving is exact, testable, and diff-friendly — the
  Renderer still emits only the cells that actually changed. Two stacked dim
  overlays dim the base frame twice; that is visible and intended.
- **A dialog has no `rect()` until its first `draw()`.** It sizes and centers
  itself from the Screen's dimensions, which it only sees when drawn. A mouse
  event arriving in the same input batch that pushed the dialog is therefore
  swallowed rather than hit-tested. `Dialog::layout(cols, rows)` is public as
  the escape hatch.
- **Pop before you destroy.** Non-owning storage buys re-entrancy safety at
  the price of a lifetime rule. It bites in one specific place: an app that
  rebuilds its widgets on a resize — which still reaches `on_event` while
  modal, by design — must not destroy a pushed dialog. For the same reason
  `Dialog` deletes its copy and move operations: it holds `Widget*` to its own
  members and callbacks that capture `this`, so a copy would leave every one
  of them pointing at the original.
- **An open overlay costs a Screen-sized snapshot per rendered frame.**
  A single snapshot serves the entire stack, including `Backdrop::None`.
- **The stack is a stack, not a set.** Pushing the same widget twice needs two
  pops. Cheap to detect, but "dumb vector" is easier to reason about than a
  container with opinions.
