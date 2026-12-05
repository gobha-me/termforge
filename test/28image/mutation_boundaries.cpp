#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <vector>

#include "termforge/core/types.hpp"

using termforge::Image;
using termforge::Pixel;
using termforge::Rect;

TEST_CASE("Rect: touching edges return the canonical empty rectangle",
          "[image][rect][failure][mutation-boundary]") {
  SECTION("only the horizontal intervals touch") {
    const Rect left{2, 3, 2, 4};
    const Rect right{4, 1, 3, 8};

    CHECK(left.intersect(right) == Rect{});
    CHECK(right.intersect(left) == Rect{});

    const Rect overlapping{2, 3, 3, 4};
    CHECK(overlapping.intersect(right) == Rect{4, 3, 1, 4});
    CHECK(right.intersect(overlapping) == Rect{4, 3, 1, 4});
  }

  SECTION("only the vertical intervals touch") {
    const Rect top{2, 3, 4, 2};
    const Rect bottom{1, 5, 8, 3};

    CHECK(top.intersect(bottom) == Rect{});
    CHECK(bottom.intersect(top) == Rect{});

    const Rect overlapping{2, 3, 4, 3};
    CHECK(overlapping.intersect(bottom) == Rect{2, 5, 4, 1});
    CHECK(bottom.intersect(overlapping) == Rect{2, 5, 4, 1});
  }
}

TEST_CASE("Image: cropped blend preserves the source row stride",
          "[image][failure][mutation-boundary]") {
  const Image source{3, 3,
                     std::vector<Pixel>{{1, 2, 3, 255},
                                        {11, 12, 13, 255},
                                        {21, 22, 23, 255},
                                        {31, 32, 33, 255},
                                        {41, 42, 43, 255},
                                        {51, 52, 53, 255},
                                        {61, 62, 63, 255},
                                        {71, 72, 73, 255},
                                        {81, 82, 83, 255}}};
  Image destination{2, 2, std::vector<Pixel>(4, Pixel{0, 0, 0, 0})};

  destination.blend(source, Rect{1, 1, 2, 2}, 0, 0);

  CHECK(destination.at(0, 0) == Pixel{41, 42, 43, 255});
  CHECK(destination.at(1, 0) == Pixel{51, 52, 53, 255});
  CHECK(destination.at(0, 1) == Pixel{71, 72, 73, 255});
  CHECK(destination.at(1, 1) == Pixel{81, 82, 83, 255});

  CHECK(source.at(0, 0) == Pixel{1, 2, 3, 255});
  CHECK(source.at(1, 0) == Pixel{11, 12, 13, 255});
  CHECK(source.at(2, 0) == Pixel{21, 22, 23, 255});
  CHECK(source.at(0, 1) == Pixel{31, 32, 33, 255});
  CHECK(source.at(1, 1) == Pixel{41, 42, 43, 255});
  CHECK(source.at(2, 1) == Pixel{51, 52, 53, 255});
  CHECK(source.at(0, 2) == Pixel{61, 62, 63, 255});
  CHECK(source.at(1, 2) == Pixel{71, 72, 73, 255});
  CHECK(source.at(2, 2) == Pixel{81, 82, 83, 255});
}

TEST_CASE("Image: cropped blend keeps its alignment when both images clip",
          "[image][failure][mutation-boundary]") {
  constexpr Pixel background{0, 0, 0, 255};
  const Image source{3, 3,
                     std::vector<Pixel>{{1, 2, 3, 255},
                                        {11, 12, 13, 255},
                                        {21, 22, 23, 255},
                                        {255, 0, 0, 128},
                                        {9, 8, 7, 0},
                                        {51, 52, 53, 255},
                                        {61, 62, 63, 255},
                                        {71, 72, 73, 255},
                                        {81, 82, 83, 255}}};
  Image destination{4, 3, std::vector<Pixel>(12, background)};

  // Trimming source x = -1 shifts the paste right by one. The destination
  // then clips source row 0 at the top and source column 2 at the right.
  destination.blend(source, Rect{-1, 0, 4, 3}, 1, -1);

  const Pixel expected[] = {
      background, background, {128, 0, 0, 255},  background,
      background, background, {61, 62, 63, 255}, {71, 72, 73, 255},
      background, background, background,        background};
  CHECK(std::ranges::equal(destination.pixels(), expected));
}

TEST_CASE("Image: a top-clipped crop blends into a translucent destination",
          "[image][failure]") {
  constexpr Pixel background{0, 0, 0, 128};
  const Image source{3, 3,
                     std::vector<Pixel>{{7, 8, 9, 255},
                                        {255, 0, 0, 128},
                                        {13, 17, 19, 0},
                                        {23, 29, 31, 255},
                                        {37, 41, 43, 255},
                                        {0, 0, 255, 128},
                                        {47, 53, 59, 255},
                                        {61, 67, 71, 255},
                                        {73, 79, 83, 255}}};
  Image destination{3, 3, std::vector<Pixel>(9, background)};

  // Source clipping moves the paste down a row. Destination clipping drops
  // the first source column and the last source row.
  destination.blend(source, Rect{0, -1, 3, 4}, -1, 0);

  const Pixel expected[] = {
      background,        background,       background, // y = 0
      {170, 0, 0, 192},  background,       background, // y = 1
      {37, 41, 43, 255}, {0, 0, 170, 192}, background, // y = 2
  };
  CHECK(std::ranges::equal(destination.pixels(), expected));
}

TEST_CASE("Image: self-blend keeps the clipped crop aligned without smearing",
          "[image][failure][mutation-boundary]") {
  Image image{3, 3,
              std::vector<Pixel>{{0, 0, 0, 128},
                                 {30, 0, 0, 128},
                                 {60, 0, 0, 128},
                                 {90, 0, 0, 128},
                                 {120, 0, 0, 128},
                                 {150, 0, 0, 128},
                                 {180, 0, 0, 128},
                                 {210, 0, 0, 128},
                                 {240, 0, 0, 128}}};

  // Clipping one row and column from the source shifts its paste to (1, 1).
  // The last composite still reads the original pixel at (1, 1).
  image.blend(image, Rect{-1, -1, 3, 3}, 0, 0);

  const Pixel expected[] = {
      {0, 0, 0, 128},   {30, 0, 0, 128},  {60, 0, 0, 128},
      {90, 0, 0, 128},  {40, 0, 0, 192},  {70, 0, 0, 192},
      {180, 0, 0, 128}, {130, 0, 0, 192}, {160, 0, 0, 192},
  };
  CHECK(std::ranges::equal(image.pixels(), expected));
}

TEST_CASE("Image: fill clips the right and bottom edges",
          "[image][failure][mutation-boundary]") {
  constexpr Pixel background{1, 2, 3, 255};
  constexpr Pixel mark{4, 5, 6, 7};
  Image image{4, 3, std::vector<Pixel>(12, background)};

  image.fill(Rect{2, 1, 4, 5}, mark);

  const Pixel expected[] = {
      background, background, background, background, // y = 0
      background, background, mark,       mark,       // y = 1
      background, background, mark,       mark,       // y = 2
  };
  CHECK(std::ranges::equal(image.pixels(), expected));
}

TEST_CASE("Image: a clipped slice owns the surviving pixels in row order",
          "[image][failure][mutation-boundary]") {
  constexpr Pixel first{5, 6, 7, 0};
  constexpr Pixel middle{8, 9, 10, 128};
  constexpr Pixel last{11, 12, 13, 255};
  constexpr Pixel second_row_first{14, 15, 16, 255};
  constexpr Pixel second_row_middle{17, 18, 19, 128};
  constexpr Pixel second_row_last{20, 21, 22, 0};
  constexpr Pixel outside{1, 2, 3, 255};
  const Image source{4,
                     3,
                     {outside, outside, outside, outside, outside, first,
                      middle, last, outside, second_row_first,
                      second_row_middle, second_row_last}};

  // Only the bottom-right 3x2 pixels survive the crop.
  auto slice = source.sub(Rect{1, 1, 5, 4});
  REQUIRE(slice.width() == 3);
  REQUIRE(slice.height() == 2);
  const Pixel expected[] = {
      first,          middle, last, second_row_first, second_row_middle,
      second_row_last};
  CHECK(std::ranges::equal(slice.pixels(), expected));

  slice.at(0, 0) = Pixel{23, 24, 25, 255};
  CHECK(source.at(1, 1) == first);
}

TEST_CASE("Image: a blit clipped on both images copies straight RGBA",
          "[image][failure]") {
  constexpr Pixel background{1, 2, 3, 255};
  const Image source{4, 3,
                     std::vector<Pixel>{{10, 11, 12, 255},
                                        {20, 21, 22, 255},
                                        {30, 31, 32, 0},
                                        {40, 41, 42, 128},
                                        {50, 51, 52, 255},
                                        {60, 61, 62, 255},
                                        {70, 71, 72, 255},
                                        {80, 81, 82, 255},
                                        {90, 91, 92, 255},
                                        {100, 101, 102, 255},
                                        {110, 111, 112, 255},
                                        {120, 121, 122, 255}}};
  Image destination{3, 3, std::vector<Pixel>(9, background)};

  // The out-of-source top row shifts the paste down. The destination clips
  // the left column and bottom row of the remaining crop.
  destination.blit(source, Rect{1, -1, 4, 4}, -1, 0);

  const Pixel expected[] = {
      background,        background,        background, // y = 0
      {30, 31, 32, 0},   {40, 41, 42, 128}, background, // y = 1
      {70, 71, 72, 255}, {80, 81, 82, 255}, background, // y = 2
  };
  CHECK(std::ranges::equal(destination.pixels(), expected));
}

TEST_CASE("Image: trimming a crop can move the entire paste out of bounds",
          "[image][failure]") {
  constexpr Pixel background{1, 2, 3, 255};
  constexpr Pixel top{10, 11, 12, 255};
  constexpr Pixel bottom{20, 21, 22, 255};
  const Image source{2, 2, {top, {30, 31, 32, 255}, bottom, {40, 41, 42, 255}}};
  const Pixel untouched[] = {background, background, background,
                             background, background, background};
  Image copied{3, 2, std::vector<Pixel>(6, background)};
  Image blended = copied;
  constexpr Rect crop{-2, 0, 4, 2};

  // Source clipping moves the paste from x = 1 to x = 3.
  copied.blit(source, crop, 1, 0);
  blended.blend(source, crop, 1, 0);
  CHECK(std::ranges::equal(copied.pixels(), untouched));
  CHECK(std::ranges::equal(blended.pixels(), untouched));

  // One column to the left leaves exactly the first source column visible.
  const Pixel expected[] = {background, background, top,
                            background, background, bottom};
  copied.blit(source, crop, 0, 0);
  blended.blend(source, crop, 0, 0);
  CHECK(std::ranges::equal(copied.pixels(), expected));
  CHECK(std::ranges::equal(blended.pixels(), expected));
}

TEST_CASE("Image: trimming a distant crop can move the paste into view",
          "[image][boundary]") {
  constexpr auto min = std::numeric_limits<int>::min();
  constexpr auto max = std::numeric_limits<int>::max();
  constexpr Pixel background{0, 0, 0, 255};
  constexpr Pixel transparent{9, 8, 7, 0};
  constexpr Pixel half_red{255, 0, 0, 128};
  constexpr Pixel green{0, 255, 0, 255};
  constexpr Pixel blue{0, 0, 255, 255};
  constexpr Pixel excluded{255, 255, 255, 255};
  const Image source{3,
                     3,
                     {transparent, half_red, excluded, green, blue, excluded,
                      excluded, excluded, excluded}};
  Image copied{3, 3, std::vector<Pixel>(9, background)};
  Image blended = copied;

  // The crop ends at (2, 2). Trimming its negative origin shifts the paste
  // into view at (1, 1), leaving the source's last row and column out.
  constexpr Rect crop{min + 3, min + 3, max, max};
  copied.blit(source, crop, min + 4, min + 4);
  blended.blend(source, crop, min + 4, min + 4);

  const Pixel expected_copy[] = {
      background, background, background, background, transparent,
      half_red,   background, green,      blue,
  };
  const Pixel expected_blend[] = {
      background,       background, background, background, background,
      {128, 0, 0, 255}, background, green,      blue,
  };
  CHECK(std::ranges::equal(copied.pixels(), expected_copy));
  CHECK(std::ranges::equal(blended.pixels(), expected_blend));
}

TEST_CASE("Image: empty atlas crops leave both copy and blend untouched",
          "[image][failure]") {
  constexpr Pixel background{1, 2, 3, 128};
  const Image atlas{2,
                    2,
                    {{10, 11, 12, 255},
                     {20, 21, 22, 128},
                     {30, 31, 32, 0},
                     {40, 41, 42, 255}}};
  const Pixel expected[] = {background, background, background, background};
  const Rect crops[] = {
      {0, 0, 0, 2},  {0, 0, 2, 0}, {1, 0, -1, 2}, {0, 1, 2, -1},
      {-2, 0, 2, 2}, {2, 0, 2, 2}, {0, -2, 2, 2}, {0, 2, 2, 2},
  };

  for (const auto& crop : crops) {
    CAPTURE(crop.x, crop.y, crop.w, crop.h);
    const auto slice = atlas.sub(crop);
    CHECK(slice.empty());
    CHECK(slice.width() == 0);
    CHECK(slice.height() == 0);
    CHECK(slice.pixels().empty());

    // The destination origin would be visible if the empty source crop
    // were accidentally ignored. Check all pixels, not just the origin.
    Image copied{2, 2, std::vector<Pixel>(4, background)};
    Image blended = copied;
    copied.blit(atlas, crop, 0, 0);
    blended.blend(atlas, crop, 0, 0);
    CHECK(std::ranges::equal(copied.pixels(), expected));
    CHECK(std::ranges::equal(blended.pixels(), expected));
  }
}

TEST_CASE("Image: cropped blend respects mixed alpha on both row strides",
          "[image]") {
  constexpr Pixel outside{19, 29, 39, 255};
  constexpr Pixel hidden{9, 8, 7, 0};
  constexpr Pixel blue{0, 0, 255, 255};
  constexpr Pixel translucent{5, 6, 7, 128};
  const Image atlas{4,
                    3,
                    {outside,
                     outside,
                     outside,
                     outside,
                     outside,
                     {255, 255, 255, 0},
                     {255, 0, 0, 128},
                     outside,
                     outside,
                     {0, 255, 0, 128},
                     {11, 22, 33, 255},
                     outside}};
  Image destination{4,
                    3,
                    {outside, hidden, blue, outside, outside, hidden,
                     translucent, outside, outside, outside, outside, outside}};

  // The crop spans two rows but neither row is contiguous with the next.
  // Transparent-on-transparent must preserve even the destination's hidden
  // RGB bytes; the other three positions exercise different alpha cases.
  destination.blend(atlas, Rect{1, 1, 2, 2}, 1, 0);

  const Pixel expected[] = {
      outside,           hidden,  {128, 0, 127, 255},
      outside,           outside, {0, 255, 0, 128},
      {11, 22, 33, 255}, outside, outside,
      outside,           outside, outside,
  };
  CHECK(std::ranges::equal(destination.pixels(), expected));
}

TEST_CASE("Image: a clipped self-blit copies original RGBA across both axes",
          "[image][failure][mutation-boundary]") {
  constexpr Pixel a{10, 11, 12, 0};
  constexpr Pixel b{20, 21, 22, 128};
  constexpr Pixel c{30, 31, 32, 255};
  constexpr Pixel d{40, 41, 42, 255};
  constexpr Pixel e{50, 51, 52, 128};
  constexpr Pixel f{60, 61, 62, 0};
  constexpr Pixel g{70, 71, 72, 255};
  constexpr Pixel h{80, 81, 82, 255};
  constexpr Pixel i{90, 91, 92, 255};
  constexpr Pixel j{100, 101, 102, 255};
  constexpr Pixel k{110, 111, 112, 255};
  constexpr Pixel l{120, 121, 122, 255};
  Image image{4, 3, {a, b, c, d, e, f, g, h, i, j, k, l}};

  SECTION("clipping shifts the paste and preserves the pre-edit source") {
    // Trimming the negative crop origin shifts the paste to (1, 1).
    // The bottom of the paste is clipped and the two surviving rows overlap
    // the source, so row 2 must read the original f and g, not copies of a/b.
    image.blit(image, Rect{-1, -1, 4, 4}, 0, 0);
    const Pixel expected[] = {a, b, c, d, e, a, b, c, i, e, f, g};
    CHECK(std::ranges::equal(image.pixels(), expected));
  }

  SECTION("an unrepresentable adjusted paste origin is a no-op") {
    constexpr auto max = std::numeric_limits<int>::max();
    image.blit(image, Rect{-1, -1, 4, 4}, max, 0);
    image.blit(image, Rect{-1, -1, 4, 4}, 0, max);
    const Pixel expected[] = {a, b, c, d, e, f, g, h, i, j, k, l};
    CHECK(std::ranges::equal(image.pixels(), expected));
  }
}
