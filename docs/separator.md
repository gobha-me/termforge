# Separator

Include `<termforge/widgets/separator.hpp>` and link `termforge::lib`.
`termforge::Separator` is a non-focusable widget for dividing sections of a
cell layout. Assign its rectangle with `set_geometry()` and call `draw()` as
part of the normal render pass. The default is a horizontal line. Select
`ScrollOrientation::Vertical` with `set_orientation()` for a vertical line.

```cpp
termforge::Separator heading{"Progress"};
heading.set_geometry({2, 6, 26, 1});
heading.set_style(termforge::BorderStyle::Ascii);
heading.draw(screen);
```

The rule occupies the middle row or column of its rectangle. An even extent
uses the upper or left middle cell. The widget clears the rest of its
rectangle to its background on each draw. Empty rectangles draw nothing, and
screen clipping preserves the rule and label positions from the assigned
rectangle. A wide glyph cut by a screen edge follows `Screen::write_text()`
clipping and leaves a space in its surviving cell.

The optional label is centered and trimmed to fit by display columns. For a
horizontal rule, the label needs a space and at least one rule cell on each
side. For a vertical rule, it reads left to right across the middle row, with
at least one rule cell above and below. If the label is empty or its fitted
prefix has zero display width, the rule is continuous. The constructor and
`set_label()` strip controls with TermForge's text sanitizer before measuring
the label. `label()` returns the sanitized text.

The widget defaults to `BorderStyle::Single`. A widget theme supplies its
glyph family, muted foreground and content background. Explicit `set_style()`
and `set_colors()` take precedence over those theme values. The rule remains
visible through its glyphs on colorless terminals. `BorderStyle::Ascii` uses
`-` and `|` for the rule. Supply an ASCII label for an entirely ASCII result.
The Border menu in `examples/widgets_reference.cpp` applies the selected
family to the Progress separator along with the rest of the widget chrome.
