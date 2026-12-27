#pragma once

#include <algorithm>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <string_view>

#include "termforge/core/types.hpp"

namespace termforge::detail {

struct ViewportPixelPlacement {
  Rect destination;
  ImagePlacementOptions options;
};

struct PixelCropAxis {
  int source_start;
  int source_length;
  int pixel_offset;
  int cell_count;
};

// All factors and source endpoints are bounded by validated int extents.
inline auto stretch_crop_axis(std::int64_t first, int visible, int total,
                              int source_start, int source_length)
    -> std::optional<PixelCropAxis> {
  const auto left = first * source_length;
  const auto right = (first + visible) * source_length;
  if (left % total != 0 || right % total != 0) return std::nullopt;
  return PixelCropAxis{source_start + static_cast<int>(left / total),
                       static_cast<int>((right - left) / total), 0, visible};
}

inline auto exact_crop_axis(std::int64_t first, int visible, int cell_pixels,
                            int offset, int source_start, int source_length)
    -> PixelCropAxis {
  const auto first_pixel = first * cell_pixels;
  const auto end_pixel = (first + visible) * cell_pixels;
  const auto left = std::max(first_pixel, std::int64_t{offset});
  const auto right = std::min(end_pixel, std::int64_t{offset} + source_length);
  if (right <= left) return {};
  return PixelCropAxis{
      source_start + static_cast<int>(left - offset),
      static_cast<int>(right - left), static_cast<int>(left - first_pixel),
      static_cast<int>((right - first_pixel + cell_pixels - 1) / cell_pixels)};
}

// An explicit Exact crop supplies the displayed dimensions before the
// payload is borrowed. Leave invalid declarations on the validation path
// and check the crop against the actual root when a payload is needed.
inline auto declared_exact_crop_is_empty(Rect producer, Rect visible,
                                         PixelRect source, PixelPoint offset,
                                         Extent cell_pixels, Extent room)
    -> bool {
  constexpr auto max = std::numeric_limits<int>::max();
  if (source.x < 0 || source.y < 0 || source.empty() ||
      std::int64_t{source.x} + source.w > max ||
      std::int64_t{source.y} + source.h > max || offset.x < 0 || offset.y < 0 ||
      offset.x >= cell_pixels.w || offset.y >= cell_pixels.h ||
      std::int64_t{offset.x} + source.w > room.w ||
      std::int64_t{offset.y} + source.h > room.h)
    return false;

  const auto first_x = std::int64_t{visible.x} - producer.x;
  const auto first_y = std::int64_t{visible.y} - producer.y;
  return exact_crop_axis(first_x, visible.w, cell_pixels.w, offset.x, source.x,
                         source.w)
                 .cell_count == 0 ||
         exact_crop_axis(first_y, visible.h, cell_pixels.h, offset.y, source.y,
                         source.h)
                 .cell_count == 0;
}

// The visible cell interval is in producer coordinates. Its translated
// destination has the same dimensions until Exact trims unused trailing cells.
inline auto crop_viewport_pixels(Rect producer, Rect visible, Rect destination,
                                 ImagePlacementOptions options,
                                 PixelRect source, Extent cell_pixels)
    -> std::expected<ViewportPixelPlacement, std::string_view> {
  if (options.fit == PlacementFit::Stretch && visible == producer)
    return ViewportPixelPlacement{destination, options};

  const auto first_x = std::int64_t{visible.x} - producer.x;
  const auto first_y = std::int64_t{visible.y} - producer.y;
  PixelCropAxis x{}, y{};
  if (options.fit == PlacementFit::Stretch) {
    const auto sx =
        stretch_crop_axis(first_x, visible.w, producer.w, source.x, source.w);
    const auto sy =
        stretch_crop_axis(first_y, visible.h, producer.h, source.y, source.h);
    if (!sx || !sy)
      return std::unexpected("source crop has fractional pixel edges");
    x = *sx;
    y = *sy;
  } else if (options.fit == PlacementFit::Exact && !cell_pixels.empty()) {
    x = exact_crop_axis(first_x, visible.w, cell_pixels.w,
                        options.pixel_offset.x, source.x, source.w);
    y = exact_crop_axis(first_y, visible.h, cell_pixels.h,
                        options.pixel_offset.y, source.y, source.h);
  } else {
    return std::unexpected("driver does not expose the required crop geometry");
  }

  if (x.cell_count == 0 || y.cell_count == 0)
    return ViewportPixelPlacement{{}, options};

  const PixelRect crop{x.source_start, y.source_start, x.source_length,
                       y.source_length};
  if (crop != source) options.source = crop;
  options.pixel_offset = {x.pixel_offset, y.pixel_offset};
  destination.w = x.cell_count;
  destination.h = y.cell_count;
  return ViewportPixelPlacement{destination, options};
}

} // namespace termforge::detail
