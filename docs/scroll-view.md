# ScrollView

`ScrollView` is a vertical viewport for application-owned widgets. Use
`set_items` to register children with their full bounds in content cells.
Set the view's outer rectangle in screen cells during layout, then draw it
before routing input for that layout. The view borrows its children. Keep them
alive through registration, in-flight events and writes. Keep a unique,
acyclic tree and change registrations outside event dispatch. Handle
`set_items` and `set_offset` errors. Call `set_items({})` to detach surviving
children and clear their borrowed state.

The view composes a [Scrollbar](scrollbar.md), translates child coordinates
and clips each visible child to a clip-sized scratch region. Its
`viewport_rect()` is the published visible content area, excluding the bar.
A wholly clipped child neither draws nor receives new pointer hits. The same
placement determines visible pixel regions and their source crops. A draw can
give a clipped child a negative local origin because its geometry remains
the full slot in scratch coordinates.

## Input and focus

Use ordinary `App::route_mouse` with the view among the top-level widgets,
without registering its children again. A visible child under the pointer
gets first chance at a vertical wheel event in translated coordinates. Over
an empty cell or after a child declines, the view handles and consumes the
event, including at either scroll limit. A sibling underneath a gap does not
receive it. Clipped-away parts of the viewport cannot receive new hits.

Forward resize events to the view so it can invalidate stale hit geometry
before the next draw. Forward keyboard and paste events when the view has
focus, and tick the view if its children need ticks. Custom mouse routers
must forward drag and release to the capturing view before ordinary hits.

## Pixel regions

A default-blank cell can sit beneath a still-live raster. If an upper image
refuses while the lower region stays live, that lower raster remains visible.
It needs no extra payload borrow unless damage requires repaint. Use explicit
withdrawal or suspension to retire it.

The existing `Widget::pixel_region_submitted` overloads still report
synchronous acceptance. Producers opt into delayed terminal credit with
`pixel_region_acknowledged(Rect, std::uint64_t)`, which defaults to a no-op.
A delayed reply is matched to one submitted generation, including generation
zero. It cannot clear a newer edit, and matching consumes the reply once
without borrowing another payload even if the current crop is refused.
See [pixel regions](pixel-regions.md) for the wider rendering model.

## Example

[Copy the standalone example](../examples/scroll_view.cpp). Build
`termforge_example_scroll_view` with the other examples. Wheel over a label or
an empty row to scroll. Click the scrollbar track above or below the thumb
to move one viewport at a time. Narrow the terminal to see the child text
clipped to the actual viewport.
