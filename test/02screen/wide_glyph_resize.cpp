#include "termforge/core/screen.hpp"
#include <catch2/catch_test_macros.hpp>

#include <string_view>

namespace {

using termforge::Attr;
using termforge::Cell;
using termforge::Rgb;
using termforge::Screen;

constexpr std::string_view kWide = "界";
constexpr std::string_view kSpilledWide = "界\xCC\x81\xCC\x80";
constexpr std::string_view kSpilledNarrow = "a\xCC\x81\xCC\x80";
constexpr std::string_view kContinuation{"\0", 1};
constexpr Rgb kFg{17, 31, 47};
constexpr Rgb kBg{53, 67, 79};
constexpr Attr kAttrs = Attr::Bold | Attr::Underline;

TEST_CASE("Screen: column shrink pads a clipped inline wide glyph",
          "[screen][resize-415]") {
  Screen screen{3, 2};
  Screen written_at_edge{2, 2};
  REQUIRE(screen.write_text(0, 0, "A", {}, {}) == 1);
  REQUIRE(screen.write_text(1, 0, kWide, kFg, kBg, kAttrs) == 2);
  REQUIRE(screen.text_at(1, 0) == kWide);
  REQUIRE(screen.text_at(2, 0) == kContinuation);
  REQUIRE(written_at_edge.write_text(1, 0, kWide, kFg, kBg, kAttrs) == 1);
  REQUIRE(written_at_edge.text_at(1, 0) == " ");

  screen.resize(2, 2);

  const Screen& grid = screen;
  REQUIRE(grid.text_at(1, 0) == " ");
  CHECK(grid.at(1, 0).fg == kFg);
  CHECK(grid.at(1, 0).bg == kBg);
  CHECK(grid.at(1, 0).attrs == kAttrs);
  CHECK(grid.at(1, 0) == static_cast<const Screen&>(written_at_edge).at(1, 0));
  CHECK(grid.text_at(0, 0) == "A");
}

TEST_CASE("Screen: clipping a spilled wide glyph retires its unused token",
          "[screen][resize-415]") {
  Screen screen{3, 2};
  const Screen& grid = screen;
  REQUIRE(screen.write_text(1, 0, kSpilledWide, kFg, kBg, kAttrs) == 2);
  REQUIRE(screen.write_text(1, 1, kSpilledNarrow, kFg, kBg, kAttrs) == 1);
  REQUIRE(grid.text_at(1, 0) == kSpilledWide);
  REQUIRE(grid.text_at(2, 0) == kContinuation);
  const Cell clipped = grid.at(1, 0);
  const Cell retained = grid.at(1, 1);

  screen.resize(2, 2);

  CHECK(grid.text_at(1, 0) == " ");
  CHECK(grid.at(1, 0).fg == kFg);
  CHECK(grid.at(1, 0).bg == kBg);
  CHECK(grid.at(1, 0).attrs == kAttrs);
  CHECK(grid.text_at(1, 1) == kSpilledNarrow);
  CHECK(grid.at(1, 1) == retained);

  screen.resize(3, 2);
  CHECK(grid.text_at(1, 0) == " ");
  CHECK(grid.at(2, 0).blank());
  screen.at(0, 0) = clipped;
  CHECK(grid.text_at(0, 0).empty());
  REQUIRE(screen.write_text(1, 0, kSpilledWide, kFg, kBg, kAttrs) == 2);
  CHECK(grid.text_at(1, 0) == kSpilledWide);
  CHECK_FALSE(grid.at(1, 0) == clipped);
  CHECK(grid.text_at(0, 0).empty());
}

TEST_CASE("Screen: column shrink identifies a copied wide lead by its text",
          "[screen][resize-415]") {
  Screen screen{3, 2};
  const Screen& grid = screen;
  REQUIRE(screen.write_text(0, 0, kWide, kFg, kBg, kAttrs) == 2);
  screen.at(1, 1) = grid.at(0, 0);
  REQUIRE(screen.write_text(2, 1, "B", {}, {}) == 1);
  REQUIRE(grid.text_at(1, 1) == kWide);
  REQUIRE(grid.text_at(2, 1) == "B");

  screen.resize(2, 2);

  CHECK(grid.text_at(1, 1) == " ");
  CHECK(grid.at(1, 1).fg == kFg);
  CHECK(grid.at(1, 1).bg == kBg);
  CHECK(grid.at(1, 1).attrs == kAttrs);
  CHECK(grid.text_at(0, 0) == kWide);
  CHECK(grid.text_at(1, 0) == kContinuation);
}

TEST_CASE("Screen: resize preserves complete pairs and ordinary edge cells",
          "[screen][resize-415][resize-415-control]") {
  Screen screen{3, 3};
  const Screen& grid = screen;
  REQUIRE(screen.write_text(1, 0, kSpilledWide, kFg, kBg, kAttrs) == 2);
  REQUIRE(screen.write_text(1, 1, kWide, kFg, kBg, kAttrs) == 2);
  REQUIRE(screen.write_text(1, 1, kSpilledNarrow, kFg, kBg, kAttrs) == 1);
  REQUIRE(screen.write_text(1, 2, kWide, kFg, kBg, kAttrs) == 2);
  screen.at(1, 2) = Cell{};
  screen.at(1, 2).bg = kBg;
  const Cell ordinary = grid.at(1, 1);
  const Cell empty = grid.at(1, 2);

  screen.resize(3, 4);
  CHECK(grid.text_at(1, 0) == kSpilledWide);
  CHECK(grid.text_at(2, 0) == kContinuation);
  REQUIRE(grid.text_at(2, 1) == kContinuation);
  REQUIRE(grid.text_at(2, 2) == kContinuation);
  REQUIRE(screen.write_text(0, 0, kSpilledWide, kFg, kBg, kAttrs) == 2);

  screen.resize(2, 3);
  CHECK(grid.text_at(0, 0) == kSpilledWide);
  CHECK(grid.text_at(1, 0) == kContinuation);
  CHECK(grid.text_at(1, 1) == kSpilledNarrow);
  CHECK(grid.at(1, 1) == ordinary);
  CHECK(grid.text_at(1, 2).empty());
  CHECK(grid.at(1, 2) == empty);

  screen.resize(0, 3);
  CHECK(grid.cols() == 0);
  CHECK(grid.rows() == 3);
  CHECK(grid.text_at(0, 0).empty());
  screen.resize(3, 3);
  CHECK(grid.cols() == 3);
  CHECK(grid.rows() == 3);
  for (int y = 0; y < grid.rows(); ++y)
    for (int x = 0; x < grid.cols(); ++x)
      CHECK(grid.at(x, y) == Cell{});
}

TEST_CASE("Screen: a surviving pair keeps its shared spill after clipping",
          "[screen][resize-415][resize-415-control]") {
  Screen screen{3, 2};
  const Screen& grid = screen;
  REQUIRE(screen.write_text(0, 0, kSpilledWide, kFg, kBg, kAttrs) == 2);
  const Cell shared = grid.at(0, 0);
  screen.at(1, 1) = shared;
  screen.at(2, 1) = grid.at(1, 0);
  REQUIRE(grid.at(1, 1) == shared);
  REQUIRE(grid.text_at(1, 1) == kSpilledWide);
  REQUIRE(grid.text_at(2, 1) == kContinuation);

  screen.resize(2, 2);

  CHECK(grid.text_at(0, 0) == kSpilledWide);
  CHECK(grid.at(0, 0) == shared);
  CHECK(grid.text_at(1, 0) == kContinuation);
}

} // namespace
