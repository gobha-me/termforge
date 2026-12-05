#include "termforge/core/screen.hpp"

#include <algorithm>
#include <atomic>
#include <limits>
#include <stdexcept>

#include "detail/sanitize.hpp"
#include "detail/utf8.hpp"
#include "detail/width.hpp"
#include "termforge/core/text.hpp"

namespace termforge {
namespace {

// Spill identities appear in renderer shadows after their Screen entry may
// have been reclaimed. Process-unique, never-reused ids make an old shadow a
// conservative mismatch rather than a false equality. Allocation failure is
// already an ordinary throwing boundary for Screen text; exhausting uint64 is
// treated the same way rather than wrapping into a live identity.
std::atomic<std::uint64_t> g_next_spill_token{1};

auto next_spill_token() -> std::uint64_t {
  std::uint64_t token = g_next_spill_token.load(std::memory_order_relaxed);
  while (token != std::numeric_limits<std::uint64_t>::max()) {
    if (g_next_spill_token.compare_exchange_weak(token, token + 1,
                                                 std::memory_order_relaxed,
                                                 std::memory_order_relaxed))
      return token;
  }
  throw std::overflow_error{"termforge: cell spill token space exhausted"};
}

// Share cluster boundaries between the prepared and ordinary text paths.
auto grapheme_end(std::string_view text, std::size_t end) -> std::size_t {
  while (end < text.size()) {
    char32_t mark = 0;
    std::size_t len = 0;
    if (!detail::utf8_decode(text.substr(end), mark, len) ||
        detail::char_width(mark) != 0)
      break;
    end += len;
  }
  return end;
}

auto shared_spill_slots(std::size_t cells) -> std::size_t {
  // A first TreeView draw can target any Screen and spill in every cell.
  // Reserve one owner slot per cell outside draw, plus a smaller runway for
  // dead tokens so successive repaints do not sweep a full grid per spill.
  // A sweep leaves at most cells live entries, guaranteeing at least a
  // quarter-grid's worth of insertions before another capacity-driven sweep.
  // This bounds the persistent side table to about 1.25 slots per cell on
  // large grids instead of doubling it; tiny grids need only eight extra.
  // The grid vector's element size bounds cells far below SIZE_MAX / 2.
  return cells == 0 ? 0 : cells + std::max(std::size_t{8}, cells / 4);
}

} // namespace

Screen::Screen(int cols, int rows)
    : m_cols(cols < 0 ? 0 : cols), m_rows(rows < 0 ? 0 : rows),
      m_cells(static_cast<std::size_t>(m_cols) *
              static_cast<std::size_t>(m_rows)),
      m_shared_spills(shared_spill_slots(m_cells.size())) {
}

auto Screen::resize(int cols, int rows) -> void {
  cols = cols < 0 ? 0 : cols;
  rows = rows < 0 ? 0 : rows;
  std::vector<Cell> next(static_cast<std::size_t>(cols) *
                         static_cast<std::size_t>(rows));
  // Provision the new side table before changing the grid. After clipping
  // and sweeping, at most one surviving spill per new grid cell remains.
  std::vector<SharedSpillEntry> next_shared(shared_spill_slots(next.size()));
  const int copy_cols = std::min(m_cols, cols);
  const int copy_rows = std::min(m_rows, rows);
  for (int r = 0; r < copy_rows; ++r)
    for (int c = 0; c < copy_cols; ++c)
      next[static_cast<std::size_t>(r) * static_cast<std::size_t>(cols) +
           static_cast<std::size_t>(c)] =
          m_cells[static_cast<std::size_t>(r) *
                      static_cast<std::size_t>(m_cols) +
                  static_cast<std::size_t>(c)];
  m_cols = cols;
  m_rows = rows;
  m_cells = std::move(next);
  if (has_spills()) m_spill_reclaim_pending = true;
  reclaim_unused_spills();
  for (std::size_t i = 0; i < m_shared_spill_count; ++i)
    next_shared[i] = std::move(m_shared_spills[i]);
  m_shared_spills = std::move(next_shared);
}

auto Screen::at(int x, int y) const -> const Cell& {
  if (x < 0 || y < 0 || x >= m_cols || y >= m_rows) return m_out_of_bounds;
  return m_cells[static_cast<std::size_t>(y) *
                     static_cast<std::size_t>(m_cols) +
                 static_cast<std::size_t>(x)];
}

auto Screen::at(int x, int y) -> Cell& {
  if (x >= 0 && y >= 0 && x < m_cols && y < m_rows)
    m_mutable_cell_access_exposed = true;
  return mutable_cell(x, y);
}

auto Screen::mutable_cell(int x, int y) noexcept -> Cell& {
  if (x < 0 || y < 0 || x >= m_cols || y >= m_rows) {
    // Return a throwaway so callers can't corrupt the grid via OOB writes.
    static Cell sink;
    sink = Cell{};
    return sink;
  }
  return m_cells[static_cast<std::size_t>(y) *
                     static_cast<std::size_t>(m_cols) +
                 static_cast<std::size_t>(x)];
}

auto Screen::find_shared_spill(std::uint64_t token) const noexcept
    -> SharedSpillEntry* {
  const auto entries =
      std::span{m_shared_spills}.first(m_shared_spill_count);
  const auto it = std::lower_bound(
      entries.begin(), entries.end(), token,
      [](const SharedSpillEntry& entry, std::uint64_t key) {
        return entry.token < key;
      });
  return it != entries.end() && it->token == token ? &*it : nullptr;
}

auto Screen::has_spills() const noexcept -> bool {
  return !m_spills.empty() || m_shared_spill_count != 0;
}

auto Screen::cell_text(const Cell& cell) const noexcept -> std::string_view {
  if (cell.m_text_size == Cell::kSpilledText) {
    const auto it = m_spills.find(cell.m_text_token);
    if (it != m_spills.end()) return it->second.text;
    const auto* shared = find_shared_spill(cell.m_text_token);
    return shared ? std::string_view{*shared->text} : std::string_view{};
  }
  return std::string_view{cell.m_inline_text.data(), cell.m_text_size};
}

auto Screen::text_at(int x, int y) const noexcept -> std::string_view {
  if (x < 0 || y < 0 || x >= m_cols || y >= m_rows) return {};
  return cell_text(
      m_cells[static_cast<std::size_t>(y) * static_cast<std::size_t>(m_cols) +
              static_cast<std::size_t>(x)]);
}

auto Screen::reset_text(Cell& cell) noexcept -> void {
  cell.m_text_token = 0;
  cell.m_inline_text.fill('\0');
  cell.m_text_size = 0;
}

auto Screen::set_text(Cell& cell, std::string_view text,
                      const std::shared_ptr<const std::string>& prepared)
    -> void {
  if (cell_text(cell) == text) return;
  const bool replaced_spill = cell.m_text_size == Cell::kSpilledText;
  if (text.size() <= Cell::kInlineTextBytes) {
    reset_text(cell);
    std::copy(text.begin(), text.end(), cell.m_inline_text.begin());
    cell.m_text_size = static_cast<std::uint8_t>(text.size());
    if (replaced_spill) m_spill_reclaim_pending = true;
    return;
  }
  const std::uint64_t token = next_spill_token();
  // Acquire ownership before changing the Cell, so allocation failure in
  // the ordinary path preserves the previous complete grapheme.
  if (prepared) {
    if (m_shared_spill_count == m_shared_spills.size()) {
      m_spill_reclaim_pending = true;
      reclaim_unused_spills();
    }
    // A full sweep leaves at most m_cells.size() entries, so the pre-sized
    // table always has a spare slot. Each insertion gets a fresh identity,
    // including re-painting a previously reclaimed prepared grapheme.
    m_shared_spills[m_shared_spill_count++] = {token, prepared, true};
  } else {
    m_spills.emplace(token, SpillEntry{std::string{text}, true});
  }
  reset_text(cell);
  cell.m_text_token = token;
  cell.m_text_size = Cell::kSpilledText;
  ++m_new_spills_since_reclaim;
  if (replaced_spill) m_spill_reclaim_pending = true;
}

auto Screen::append_text(Cell& cell, std::string_view suffix) -> void {
  std::string combined{cell_text(cell)};
  combined.append(suffix);
  set_text(cell, combined);
}

auto Screen::restore_cell(int x, int y, const Cell& source,
                          std::string_view text) -> void {
  if (x < 0 || y < 0 || x >= m_cols || y >= m_rows) return;
  Cell& target = mutable_cell(x, y);
  const bool replaced_spill = target.m_text_size == Cell::kSpilledText;
  Cell replacement;
  replacement.image_id = source.image_id;
  replacement.fg = source.fg;
  replacement.bg = source.bg;
  replacement.attrs = source.attrs;
  set_text(replacement, text);
  target = replacement;
  if (replaced_spill) m_spill_reclaim_pending = true;
  maybe_reclaim_spills_after_mutation();
}

auto Screen::clear_cell(int x, int y) -> void {
  restore_cell(x, y, Cell{}, {});
}

auto Screen::maybe_reclaim_spills_after_mutation() -> void {
  // One sweep per grid's worth of new spills amortizes the grid and spill
  // walk over the insertions that made it necessary. Tiny grids still get a
  // short runway so a hot one-cell counter does not scan on every update,
  // while its stale storage remains bounded independently of resize/present.
  constexpr std::size_t kMinSpillsBetweenSweeps = 64;
  const std::size_t interval =
      std::max(kMinSpillsBetweenSweeps, m_cells.size());
  if (m_new_spills_since_reclaim < interval) return;
  m_spill_reclaim_pending = true;
  reclaim_unused_spills();
}

auto Screen::reclaim_unused_spills() const -> void {
  if (!has_spills()) {
    m_new_spills_since_reclaim = 0;
    m_spill_reclaim_pending = false;
    return;
  }
  if (!m_spill_reclaim_pending && !m_mutable_cell_access_exposed) return;
  for (auto& spill : m_spills)
    spill.second.referenced = false;
  for (std::size_t i = 0; i < m_shared_spill_count; ++i)
    m_shared_spills[i].referenced = false;
  for (const Cell& cell : m_cells) {
    if (cell.m_text_size != Cell::kSpilledText) continue;
    const auto it = m_spills.find(cell.m_text_token);
    if (it != m_spills.end())
      it->second.referenced = true;
    else if (auto* shared = find_shared_spill(cell.m_text_token))
      shared->referenced = true;
  }
  for (auto it = m_spills.begin(); it != m_spills.end();) {
    if (!it->second.referenced)
      it = m_spills.erase(it);
    else
      ++it;
  }
  // Preserve token ordering while compacting, then release the owners of
  // dead entries without resizing the backing vector.
  std::size_t live = 0;
  for (std::size_t i = 0; i < m_shared_spill_count; ++i) {
    if (!m_shared_spills[i].referenced) continue;
    if (i != live) m_shared_spills[live] = std::move(m_shared_spills[i]);
    ++live;
  }
  for (std::size_t i = live; i < m_shared_spill_count; ++i)
    m_shared_spills[i] = {};
  m_shared_spill_count = live;
  m_new_spills_since_reclaim = 0;
  m_spill_reclaim_pending = false;
}

auto Screen::clear() -> void {
  const Cell defaults;
  clear(defaults.fg, defaults.bg, defaults.attrs);
}

auto Screen::clear(Rgb fg, Rgb bg, Attr attrs) -> void {
  m_spills.clear();
  for (std::size_t i = 0; i < m_shared_spill_count; ++i)
    m_shared_spills[i] = {};
  m_shared_spill_count = 0;
  m_new_spills_since_reclaim = 0;
  m_spill_reclaim_pending = false;
  Cell fill;
  fill.fg = fg;
  fill.bg = bg;
  fill.attrs = attrs;
  std::fill(m_cells.begin(), m_cells.end(), fill);
}

auto Screen::fill_rect(int x, int y, int w, int h, Rgb fg, Rgb bg, Attr attrs)
    -> void {
  // The same clip Image::fill does (image.cpp), in the same arithmetic. The
  // longhand this replaces computed x + w in int, so a rect starting near
  // INT_MAX wrapped and std::min picked the wrapped value: a rect that
  // genuinely covered the screen was silently dropped. #63 widened the pixel
  // grid to int64 for exactly that; the cell grid kept the overflow until
  // #102. An empty or non-positive rect needs no early return — intersect
  // returns an empty Rect and the loops run zero times.
  const Rect r = Rect{x, y, w, h}.intersect(Rect{0, 0, m_cols, m_rows});
  if (r.w > 0 && r.h > 0 && has_spills()) m_spill_reclaim_pending = true;
  Cell fill;
  fill.fg = fg;
  fill.bg = bg;
  fill.attrs = attrs;
  for (int yy = r.y; yy < r.y + r.h; ++yy) {
    const std::size_t first =
        static_cast<std::size_t>(yy) * static_cast<std::size_t>(m_cols) +
        static_cast<std::size_t>(r.x);
    const auto row =
        std::span<Cell>{m_cells}.subspan(first, static_cast<std::size_t>(r.w));
    std::fill(row.begin(), row.end(), fill);
  }
}

auto Screen::prepare_spills(std::string_view clean)
    -> std::vector<PreparedSpill> {
  std::vector<PreparedSpill> result;
  for (std::size_t i = 0; i < clean.size();) {
    char32_t cp = 0;
    std::size_t len = 0;
    if (!detail::utf8_decode(clean.substr(i), cp, len)) {
      ++i;
      continue;
    }
    if (detail::char_width(cp) == 0) {
      // A leading mark has no cell to attach to.
      i += len;
      continue;
    }
    const std::size_t end = grapheme_end(clean, i + len);
    if (end - i > Cell::kInlineTextBytes)
      result.push_back({i, std::make_shared<const std::string>(
                               clean.substr(i, end - i))});
    i = end;
  }
  return result;
}

auto Screen::write_text_impl(int x, int y, std::string_view text, Rgb fg,
                             Rgb bg, Attr attrs,
                             std::span<const PreparedSpill> prepared)
    -> WriteResult {
  // m_cols <= 0 is load-bearing, not defensive padding: since #152 a negative
  // x SURVIVES this guard, and on a zero-column grid `cx < m_cols` reads
  // `cx < 0`, which -1 satisfies -- so the straddle arm below would pad a
  // column 0 that does not exist. at() sinks the write, but `written` would
  // come back 1 for a screen with no columns.
  if (m_cols <= 0 || y < 0 || y >= m_rows || x >= m_cols) return {0, x};
  // Borrow already-safe text. The predicate lives beside the canonical
  // sanitizer and only answers true when Strip is the identity; every other
  // byte shape still takes the allocation-owning sanitizer path.
  std::string clean;
  std::string_view sv = text;
  if (!detail::is_strip_sanitized(text)) {
    clean = sanitize(text);
    sv = clean;
    // Prepared offsets refer to the original bytes, not a sanitized copy.
    prepared = {};
  }
  int cx = x; // MAY BE NEGATIVE: see the left-edge paragraph below
  int written = 0;
  // Place one grapheme per cell, advancing the column cursor by the glyph's
  // *display width* (not its byte count). A width-2 glyph (CJK/emoji) occupies
  // two columns: the glyph goes in cell cx and a "\0" continuation cell in
  // cx+1, which the renderer skips because the terminal cursor already moved
  // two columns. Combining/zero-width marks fold onto the preceding grapheme.
  //
  // BOTH edges clip, and neither relocates (#152). The cursor starts at the
  // caller's x even when that is off the left of the grid: glyphs whose
  // columns are all negative advance the cursor and paint nothing. The old
  // `start_x = x < 0 ? 0 : x` CLAMPED instead, which moved the whole string to
  // column 0 rather than dropping its off-screen prefix -- so a widget at a
  // negative rect().x (ordinary centring arithmetic) painted its content in
  // columns belonging to no span, where a hit test can never deliver a click.
  //
  // Returns the number of ON-SCREEN cells painted, so it is never more than
  // cols(); an off-screen glyph counts nothing.
  int base_cx = -1; // column of the most recent base glyph, for combining marks
  std::size_t i = 0;
  while (i < sv.size()) {
    char32_t cp = 0;
    std::size_t len = 0;
    if (!detail::utf8_decode(sv.substr(i), cp, len)) {
      ++i; // sanitize() emits only well-formed UTF-8; skip a stray byte
      continue;
    }
    const int w = detail::char_width(cp);
    if (w == 0) {
      // Combining / zero-width: append to the base grapheme so it renders as
      // one cell. Drop it if there is no base on this row yet -- and that same
      // test covers a mark whose base fell off the LEFT edge, because base_cx
      // is only ever assigned by a glyph that was actually painted. (Deleting
      // the test would not be observable: at(-1, y) returns the throwaway
      // sink, so the mark would be dropped either way. What the suite CAN
      // pin is that base_cx is never set to an off-screen or clamped column.)
      if (base_cx >= 0)
        append_text(mutable_cell(base_cx, y), sv.substr(i, len));
      i += len;
      continue;
    }
    // Commit a complete grapheme once. Besides avoiding an allocation per
    // combining mark, this preserves a spilled cell's identity when the same
    // text is painted again: replacing the base first would briefly destroy
    // the old spill before the marks rebuilt identical bytes under a new id.
    const std::size_t cluster_end = grapheme_end(sv, i + len);
    // Keep consuming zero-width marks after a base in the final column. The
    // old loop condition stopped as soon as that base advanced cx to m_cols,
    // truncating the grapheme precisely where spill storage must stay
    // lossless. A later positive-width glyph is the point where clipping ends
    // the walk.
    if (cx >= m_cols) break;
    if (w == 2 && cx == -1) {
      // A wide glyph straddling column 0: its left half is off screen, and the
      // continuation-cell contract cannot express half a glyph. Drop it and
      // pad the surviving column -- the mirror of the right-edge arm below.
      //
      // PAINTED rather than skipped, on purpose. write_text is how a widget
      // fills a run (menu_bar.cpp fills a title background one column at a
      // time), so a hole in the middle of a run is not "no content": Renderer
      // only emits cells that differ from the previous frame, so an untouched
      // column 0 keeps LAST frame's glyph beside freshly repainted neighbours.
      // Letting the ordinary path run here would be worse still -- at(-1, y)
      // sinks the base and column 0 receives a lone "\0" continuation cell,
      // which the renderer skips forever.
      //
      // base_cx is deliberately NOT set: the base is gone, so a combining mark
      // following it has nothing to fold onto.
      Cell& cell =
          mutable_cell(0, y); // m_cols >= 1, established by the guard above
      set_text(cell, " ");
      cell.fg = fg;
      cell.bg = bg;
      cell.attrs = attrs;
      ++written;
      cx += w; // -> 1
      i = cluster_end;
      continue;
    }
    if (w == 2 && cx + 1 >= m_cols) {
      // A wide glyph would straddle the right edge: pad with a space and stop.
      Cell& cell = mutable_cell(cx, y);
      set_text(cell, " ");
      cell.fg = fg;
      cell.bg = bg;
      cell.attrs = attrs;
      ++cx;
      ++written;
      break;
    }
    // The gate that replaces the old clamp: off the left edge, advance the
    // cursor and paint nothing. cx is compared, never used in arithmetic on
    // x, so an x of INT_MIN needs no special case -- every step moves cx
    // toward zero. Computing a skip count as `x + display_width(text)` would
    // reintroduce #102's signed-overflow class instead.
    if (cx >= 0) {
      Cell& cell = mutable_cell(cx, y);
      const auto cluster = sv.substr(i, cluster_end - i);
      if (cluster.size() > Cell::kInlineTextBytes) {
        while (!prepared.empty() && prepared.front().offset < i)
          prepared = prepared.subspan(1);
        if (!prepared.empty() && prepared.front().offset == i &&
            *prepared.front().text == cluster)
          set_text(cell, cluster, prepared.front().text);
        else
          set_text(cell, cluster);
      } else {
        set_text(cell, cluster);
      }
      cell.fg = fg;
      cell.bg = bg;
      cell.attrs = attrs;
      base_cx = cx;
      ++written;
      if (w == 2) {
        // Inside the same gate on purpose: the continuation is painted iff its
        // base was. cx == -1 is the straddle arm above and cx <= -2 puts both
        // columns off screen, so one is never visible without the other.
        Cell& cont = mutable_cell(cx + 1, y);
        set_text(cont, std::string_view{"\0", 1});
        cont.fg = fg;
        cont.bg = bg;
        cont.attrs = attrs;
        ++written;
      }
    }
    cx += w;
    i = cluster_end;
  }
  return {written, cx};
}

auto Screen::write_text(int x, int y, std::string_view text, Rgb fg, Rgb bg,
                        Attr attrs) -> int {
  return write_prepared_text(x, y, text, fg, bg, attrs, {});
}

auto Screen::write_prepared_text(int x, int y, std::string_view text, Rgb fg,
                                 Rgb bg, Attr attrs,
                                 std::span<const PreparedSpill> prepared)
    -> int {
  const int written =
      write_text_impl(x, y, text, fg, bg, attrs, prepared).written;
  maybe_reclaim_spills_after_mutation();
  return written;
}

auto Screen::write_styled(int x, int y, std::span<const TextSpan> spans)
    -> int {
  // The public write_text return deliberately reports only visible cells, so
  // it cannot locate the next span after a left-clipped prefix. Carry the
  // primitive's actual cursor instead: both clipping edges and wide-glyph
  // padding then behave exactly as one unstyled run would.
  int total = 0;
  int cx = x;
  for (const TextSpan& span : spans) {
    if (span.text.empty()) continue;
    const WriteResult result = write_text_impl(cx, y, span.text, span.style.fg,
                                               span.style.bg, span.style.attrs);
    cx = result.next_x;
    total += result.written;
  }
  maybe_reclaim_spills_after_mutation();
  return total;
}

auto Screen::sanitize(std::string_view in) -> std::string {
  // #149: the policy lives in text::sanitize so callers can measure what will
  // paint without a Screen; the write path runs through the same bytes here.
  return text::sanitize(in, text::SanitizeMode::Strip);
}

} // namespace termforge
