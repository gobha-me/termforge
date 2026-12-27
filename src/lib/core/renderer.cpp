#include "termforge/core/renderer.hpp"

#include <cstring>
#include <string_view>
#include <utility>

#include "detail/utf8.hpp"
#include "detail/width.hpp"

namespace termforge {

Renderer::Renderer(TerminalDriver& driver) : m_driver(driver) {
}

auto Renderer::invalidate() -> void {
  m_prev.clear();
  m_prev_cols = -1;
  m_prev_rows = -1;
}

auto Renderer::present(const Screen& screen) -> void {
  present_observed(screen, {});
}

auto Renderer::emit_cell(int x, int y, std::string_view text, Rgb fg, Rgb bg,
                         Attr attrs) -> void {
  // Both the ordinary diff and App's ANSI repair use text from Screen's
  // sanitized grapheme storage, or a literal space for a clear.
  m_driver.draw_text(x, y, text, fg, bg, attrs);
}

auto Renderer::present_observed(const Screen& screen,
                                const CellWrite& observe) -> void {
  const int cols = screen.cols();
  const int rows = screen.rows();
  const bool full =
      m_prev_cols != cols || m_prev_rows != rows || m_prev.empty();
  constexpr std::string_view continuation{"\0", 1};

  for (int y = 0; y < rows; ++y) {
    const std::size_t row_offset =
        static_cast<std::size_t>(y) * static_cast<std::size_t>(cols);
    if (cols > 0 && !full &&
        std::memcmp(screen.m_cells.data() + row_offset,
                    m_prev.data() + row_offset,
                    static_cast<std::size_t>(cols) * sizeof(Cell)) == 0)
      continue;
    bool repaint_next = false;
    for (int x = 0; x < cols; ++x) {
      const bool covered = std::exchange(repaint_next, false);
      const auto index = row_offset + static_cast<std::size_t>(x);
      const Cell& cur = screen.at(x, y);
      const bool has_next = x + 1 < cols;
      const bool check_uncover = !full && !covered && cur == m_prev[index];
      if (check_uncover) {
        // An unchanged wide lead needs repainting when its tail was replaced.
        if (!has_next) continue;
        const Cell& tail = screen.m_cells[index + 1];
        const Cell& prev_tail = m_prev[index + 1];
        if (tail == prev_tail || screen.cell_text(tail) != continuation ||
            screen.cell_text(prev_tail) == continuation)
          continue;
      }
      const auto text = cur.blank() ? std::string_view{" "}
                                    : screen.text_at(x, y);
      // The lead of a width-two grapheme emits its continuation.
      if (text.empty() || text == continuation) continue;
      // Screen stores one base scalar followed only by zero-width marks.
      char32_t base = 0;
      std::size_t length = 0;
      const bool wide = !full && (has_next || covered) &&
                        detail::utf8_decode(text, base, length) &&
                        detail::char_width(base) == 2;
      // A continuation marker can outlive its lead after a cell overwrite.
      if (check_uncover && !wide) continue;
      // Replay an unchanged covered cell only if its grapheme fits.
      if (covered && !has_next && wide && cur == m_prev[index]) continue;
      emit_cell(x, y, text, cur.fg, cur.bg, cur.attrs);
      if (observe) observe(x, y, cur, text);
      // An emitted wide glyph can overwrite its neighbour. Revisit that cell
      // even if it compares equal, and propagate if it emits another wide glyph.
      repaint_next = wide && has_next;
      // image_id cells are emitted by graphics drivers via draw_image at the
      // widget layer; the cell renderer skips them here.
    }
  }

  // Cache the frame for the next diff. Renderer is Screen's private shadow
  // consumer, so copy the contiguous grid once: the former assign(Cell{}) plus
  // at()-based overwrite performed two full non-trivial Cell writes here.
  m_prev.resize(screen.m_cells.size());
  if (!m_prev.empty())
    std::memcpy(m_prev.data(), screen.m_cells.data(),
                m_prev.size() * sizeof(Cell));
  m_prev_cols = cols;
  m_prev_rows = rows;

  // All current spill text has been resolved and the shadow now owns only
  // process-unique identities. Reclaiming an entry no live grid Cell names is
  // therefore safe: an old shadow token can cause a conservative redraw but
  // can never compare equal to later content through token reuse (#305).
  screen.reclaim_unused_spills();
}

auto Renderer::flush() -> void {
  // The frame's single write (#148). Forwarded, not re-located: the frame
  // boundary is a property of the whole App frame -- cell diff AND pixel
  // regions -- so it lives on the Renderer the App drives, not inside
  // present() where it fired before the frame's images were drawn.
  m_driver.begin_renderer_flush();
  m_driver.flush();
  if (!m_driver.renderer_flush_accepted()) {
    // present() stages the next diff baseline before the write. A refusal
    // means the terminal saw none of it, so the identical next Screen must be
    // a full repaint rather than an empty diff.
    invalidate();
  }
}

} // namespace termforge
