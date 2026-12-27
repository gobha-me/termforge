#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "support/apc.hpp"
#include "support/image.hpp"
#include "support/terminal_grid.hpp"
#include "termforge/core/app.hpp"
#include "termforge/core/byte_sink.hpp"
#include "termforge/core/image_transport.hpp"
#include "termforge/drivers/fallback_driver.hpp"
#include "termforge/drivers/kitty_driver.hpp"
#include "termforge/widgets/scroll_view.hpp"
#include "termforge/widgets/widget.hpp"

using namespace termforge;
using tfsupport::key_value;

namespace {

struct PixelLeaf final : Widget {
  Image art = tfsupport::solid(100, 70, Pixel{110, 70, 40, 255});
  Image first_art = tfsupport::solid(1, 1, Pixel{60, 90, 140, 255});
  std::array<std::byte, 3> opaque_bytes{std::byte{1}, std::byte{2},
                                        std::byte{3}};
  EncodedImage opaque_art{ImageFormat::Png, opaque_bytes, {100, 70}};
  ImagePlacementOptions placement{};
  PixelRegionState state{PixelRegionMode::Persistent, true, 7};
  bool hidden_first{false};
  bool opaque{false};
  bool decline_payload{false};
  bool malformed_scratch{false};
  int enumerations{0};
  std::vector<Rect> encoded_borrows;
  mutable std::vector<Rect> state_rects;
  mutable std::vector<Rect> placement_rects;
  std::vector<std::pair<Rect, Extent>> borrows;
  std::vector<std::pair<Rect, std::uint64_t>> submissions;

  auto draw(Screen& screen) -> void override {
    const Rect r = rect();
    screen.fill_rect(r.x, r.y, r.w, r.h, Rgb{}, Rgb{});
    for (int y = 0; y < screen.rows(); ++y)
      for (int x = 0; x < screen.cols(); ++x)
        if (r.contains(x, y))
          screen.write_text(x, y, "Q", Rgb{200, 200, 200}, Rgb{});
    if (malformed_scratch) screen.resize(1, 1);
  }

  auto pixel_regions() -> std::vector<Rect> override {
    ++enumerations;
    const Rect r = rect();
    if (hidden_first) return {{r.x, r.y, 1, 1}, r};
    return {r};
  }

  auto pixel_region_state(Rect region) const noexcept
      -> PixelRegionState override {
    state_rects.push_back(region);
    return state;
  }

  auto pixel_placement(Rect region) const noexcept
      -> ImagePlacementOptions override {
    placement_rects.push_back(region);
    return hidden_first && region.w == 1 ? ImagePlacementOptions{} : placement;
  }

  auto draw_encoded_pixels(Rect region) -> const EncodedImage* override {
    encoded_borrows.push_back(region);
    if (decline_payload) return nullptr;
    return opaque ? &opaque_art : nullptr;
  }

  auto draw_pixels(Rect region, Extent pixels) -> const Image* override {
    borrows.emplace_back(region, pixels);
    if (decline_payload) return nullptr;
    return hidden_first && region.w == 1 ? &first_art : &art;
  }

  auto pixel_region_submitted(Rect region, std::uint64_t revision) noexcept
      -> void override {
    submissions.emplace_back(region, revision);
    if (revision == state.content_revision) state.content_dirty = false;
  }

  auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
      -> void override {
    pixel_region_submitted(region, revision);
  }
};

struct FrameSink final : ByteSink {
  bool refuse{false};
  std::vector<std::string> writes;
  std::vector<bool> accepted;

  auto write(std::span<const char> bytes)
      -> std::expected<void, ErrorEvent> override {
    writes.emplace_back(bytes.begin(), bytes.end());
    accepted.push_back(!refuse);
    if (refuse)
      return std::unexpected(ErrorEvent{Severity::Warning, "sink", "refused"});
    return {};
  }
};

class ScrollPixelApp final : public App {
 public:
  PixelLeaf plate, hidden, control;
  ScrollView outer, nested;
  FrameSink sink;
  std::vector<ErrorEvent> errors;
  std::function<void(Screen&, int)> paint;
  std::function<void(const ResizeEvent&)> observe_resize;
  int frame{0};
  std::string incoming;

  auto reserve_pins() -> void {
    for (std::size_t i = 0; i < driver().max_pinned_images(); ++i)
      REQUIRE(driver().pin_image(plate.first_art));
  }

  auto run(int frames, std::unique_ptr<TerminalDriver> selected =
                           std::make_unique<KittyDriver>()) -> void {
    test_run_frames(frames, 12, 8, &unused, std::move(selected));
  }

  auto collect(Widget& widget) -> void { render_pixel_regions(widget); }

  auto register_nested() -> void {
    REQUIRE(nested.set_items(std::array{ScrollViewItem{&plate, {0, 0, 8, 6}}}));
    REQUIRE(outer.set_items(std::array{ScrollViewItem{&nested, {0, 0, 8, 6}},
                                       ScrollViewItem{&hidden, {0, 8, 1, 1}}}));
    outer.set_geometry({-2, 1, 6, 4});
    REQUIRE(outer.set_offset(1));
    plate.hidden_first = true;
    plate.placement.source = PixelRect{20, 10, 80, 60};
    plate.placement.layer = ImageLayer::above_text(2);
  }

 protected:
  auto on_render(Screen& screen) -> void override {
    driver().set_output(&sink);
    screen.clear();
    paint(screen, frame++);
  }

  auto on_event(const Event& event) -> void override {
    if (const auto* error = std::get_if<ErrorEvent>(&event))
      errors.push_back(*error);
    if (const auto* size = std::get_if<ResizeEvent>(&event);
        size != nullptr && observe_resize)
      observe_resize(*size);
  }

  auto now_steady() const -> std::chrono::steady_clock::time_point override {
    return now;
  }

  auto wait_readable(int ms) -> bool override {
    now += std::chrono::milliseconds(ms);
    return false;
  }

  auto read_available(char* out, int max) -> int override {
    const auto count = std::min(static_cast<std::size_t>(max), incoming.size());
    std::copy_n(incoming.begin(), count, out);
    incoming.erase(0, count);
    return static_cast<int>(count);
  }

 private:
  std::string unused;
  std::chrono::steady_clock::time_point now{};
};

auto check_crop(const tfsupport::Apc& apc, PixelRect crop) -> void {
  CHECK(key_value(apc, "x") == std::to_string(crop.x));
  CHECK(key_value(apc, "y") == std::to_string(crop.y));
  CHECK(key_value(apc, "w") == std::to_string(crop.w));
  CHECK(key_value(apc, "h") == std::to_string(crop.h));
}

} // namespace

TEST_CASE("ScrollView collects a physically clipped nested atlas region",
          "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.control.set_geometry({9, 6, 1, 1});
  app.paint = [&](Screen& screen, int) {
    app.outer.draw(screen);
    screen.write_text(4, 2, "S", Rgb{}, Rgb{});
    app.control.draw(screen);
    REQUIRE(app.outer.viewport_rect() == Rect{0, 1, 3, 4});
    REQUIRE(app.nested.viewport_rect() == Rect{0, 0, 3, 4});
    REQUIRE(app.plate.rect() == Rect{-2, -1, 8, 6});
    app.collect(app.outer);
    app.collect(app.control);
    CHECK(screen.text_at(4, 2) == "S");
    CHECK(screen.text_at(1, 2).empty());
    CHECK(screen.text_at(9, 6).empty());
  };
  app.run(1);

  REQUIRE(app.sink.writes.size() == 2);
  const auto placed = tfsupport::placements(app.sink.writes[0]);
  CHECK(placed.size() == 2);
  REQUIRE_FALSE(placed.empty());
  CHECK(key_value(placed.back(), "c") == "1");
  CHECK(key_value(placed.back(), "r") == "1");
  CHECK_FALSE(tfsupport::has_key(placed.back(), "x"));
  CHECK(app.sink.writes[0].find("\033[7;10H\033_Ga=p") != std::string::npos);
  REQUIRE(placed.size() == 2);
  check_crop(placed[0], {40, 20, 30, 40});
  CHECK(key_value(placed[0], "c") == "3");
  CHECK(key_value(placed[0], "r") == "4");
  CHECK(key_value(placed[0], "z") == "2");
  CHECK(app.sink.writes[0].find("\033[2;1H\033_Ga=p") != std::string::npos);

  CHECK(app.hidden.enumerations == 0);
  CHECK(app.hidden.state_rects.empty());
  CHECK(app.hidden.borrows.empty());
  CHECK(app.hidden.encoded_borrows.empty());
  REQUIRE(app.plate.encoded_borrows.size() == 1);
  CHECK(app.plate.encoded_borrows[0] == Rect{-2, -1, 8, 6});
  CHECK(app.plate.enumerations == 1);
  CHECK(app.plate.state_rects == std::vector<Rect>{{-2, -1, 8, 6}});
  CHECK(app.plate.placement_rects == std::vector<Rect>{{-2, -1, 8, 6}});
  REQUIRE(app.plate.borrows.size() == 1);
  CHECK(app.plate.borrows[0].first == Rect{-2, -1, 8, 6});
  CHECK(app.plate.borrows[0].second == Extent{64, 96});
  REQUIRE(app.plate.submissions.size() == 1);
  CHECK(app.plate.submissions[0].first == Rect{-2, -1, 8, 6});
  CHECK(app.plate.submissions[0].second == 7);
}

TEST_CASE(
    "ScrollView excludes unpublished and retired slots from pixel traversal",
    "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.paint = [&](Screen& screen, int frame) {
    app.outer.draw(screen);
    if (frame == 1) {
      app.outer.set_geometry({0, 2, 6, 4});
      app.collect(app.outer);
      app.outer.set_geometry({-2, 1, 6, 4});
    }
    if (frame == 2) REQUIRE(app.nested.set_items({}));
    app.collect(app.outer);
  };
  app.run(4);
  CHECK(app.plate.enumerations == 1);
  CHECK(app.plate.borrows.size() == 1);
  CHECK(app.plate.submissions.size() == 1);
  CHECK(app.hidden.enumerations == 0);
  REQUIRE(app.sink.writes.size() >= 4);
  CHECK(tfsupport::placements(app.sink.writes[0]).size() == 1);
  for (int frame = 1; frame < 4; ++frame)
    CHECK(tfsupport::placements(app.sink.writes[frame]).empty());
}

TEST_CASE("ScrollView keeps the authored cells on an unrepresentable crop",
          "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.plate.placement.source = PixelRect{20, 10, 79, 60};
  app.paint = [&](Screen& screen, int) {
    app.outer.draw(screen);
    app.collect(app.outer);
    for (int y = 1; y < 5; ++y)
      for (int x = 0; x < 3; ++x)
        CHECK(screen.text_at(x, y) == "Q");
  };
  app.run(3);
  REQUIRE(app.sink.writes.size() == 3);
  for (int frame = 0; frame < 3; ++frame) {
    CHECK(tfsupport::placements(app.sink.writes[frame]).empty());
    CHECK(tfsupport::total_data_transmits(app.sink.writes[frame]) == 0);
  }
  CHECK(app.plate.submissions.empty());
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
}

TEST_CASE("ScrollView retries a clean crop move without borrowing or uploading",
          "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.paint = [&](Screen& screen, int frame) {
    if (frame == 1) REQUIRE(app.outer.set_offset(2));
    app.sink.refuse = frame == 1;
    app.outer.draw(screen);
    app.collect(app.outer);
  };
  app.run(4);

  CHECK(app.plate.borrows.size() == 1);
  CHECK(app.plate.encoded_borrows.size() == 1);
  CHECK(app.plate.submissions.size() == 1);
  REQUIRE(app.sink.writes.size() == 5);
  CHECK(app.sink.accepted == std::vector<bool>{true, false, true, true, true});
  const auto initial = tfsupport::placements(app.sink.writes[0]);
  REQUIRE(initial.size() == 1);
  const auto id = key_value(initial[0], "i");
  CHECK_FALSE(id.empty());
  for (int frame = 1; frame <= 2; ++frame) {
    CAPTURE(frame);
    const auto moved = tfsupport::placements(app.sink.writes[frame]);
    REQUIRE(moved.size() == 1);
    CHECK(key_value(moved[0], "i") == id);
    check_crop(moved[0], {40, 30, 30, 40});
    CHECK(tfsupport::total_data_transmits(app.sink.writes[frame]) == 0);
  }
  CHECK(tfsupport::placements(app.sink.writes[3]).empty());
  CHECK(tfsupport::total_data_transmits(app.sink.writes[3]) == 0);
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().source == "sink");
}

TEST_CASE("ScrollView reuses a clean opaque Kitty root across a pushed resize",
          "[scrollview][pixels][scrollview-resident-resize]") {
  bool pushed = true;
  bool decline = true;
  bool refuse = false;
  bool delayed = false;
  SECTION("pushed resize with the same bytes available") {
    decline = false;
  }
  SECTION("matching viewport-only crop with a declining producer") {
    pushed = false;
  }
  SECTION("pushed resize with a declining producer") {
  }
  SECTION("refuse and retry a crop of an already confirmed root") {
    refuse = true;
  }
  SECTION("resize then receive the earlier upload OK before a refused crop") {
    delayed = true;
    refuse = true;
  }

  // Two opaque RGBA pixels (red, blue), then a real edit (green, blue).
  constexpr std::array<unsigned char, 15> original{
      0x78, 0x9c, 0xfb, 0xcf, 0xc0, 0xf0, 0x1f, 0x88,
      0xfe, 0x03, 0x00, 0x0f, 0xf8, 0x03, 0xfd};
  constexpr std::array<unsigned char, 16> changed{
      0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xf0, 0x9f, 0x81,
      0xe1, 0xff, 0x7f, 0x00, 0x0e, 0xf9, 0x03, 0xfd};
  const std::span<const std::byte> original_bytes =
      std::as_bytes(std::span{original});
  const std::span<const std::byte> changed_bytes =
      std::as_bytes(std::span{changed});
  constexpr Rect producer{0, 0, 2, 1};
  constexpr Rect full{10, 1, 2, 1};
  constexpr Rect narrow{10, 1, 1, 1};

  ScrollPixelApp app;
  app.plate.opaque = true;
  app.plate.opaque_art = {ImageFormat::Rgba32Zlib, original_bytes, {2, 1}};
  app.plate.placement.source = PixelRect{0, 0, 2, 1};
  app.plate.placement.layer = ImageLayer::above_text(2);
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  app.outer.set_geometry(full);

  const int first_ack = delayed ? 2 : 1;
  std::string receipt;
  std::uint32_t root_id = 0;
  int resize_events = 0;
  app.observe_resize = [&](const ResizeEvent& size) {
    CAPTURE(app.frame);
    REQUIRE(pushed);
    REQUIRE((app.frame == 2 || app.frame == 4));
    CHECK(size.cols == (app.frame == 2 ? 11 : 12));
    CHECK(size.rows == 8);
    CHECK_FALSE(size.cell_pixels.has_value());
    ++resize_events;
    if (delayed && app.frame == 2) {
      REQUIRE_FALSE(receipt.empty());
      CHECK(app.incoming == receipt);
      CHECK(app.plate.submissions.empty());
      CHECK(app.plate.state.content_dirty);
    }
  };

  app.paint = [&](Screen& screen, int frame) {
    CAPTURE(frame);
    const bool cropped = frame == 2 || frame == 3;
    const bool pending_initial = frame < first_ack;
    REQUIRE(screen.cols() == (pushed && cropped ? 11 : 12));
    const int expected_resizes = !pushed || frame < 2 ? 0 : frame < 4 ? 1 : 2;
    REQUIRE(resize_events == expected_resizes);
    if (!pushed && (frame == 2 || frame == 4))
      app.outer.set_geometry(cropped ? narrow : full);
    app.sink.refuse = refuse && frame == 2;
    app.plate.decline_payload = decline && frame >= 2 && frame <= 4;
    if (frame == 5) {
      app.plate.opaque_art.bytes = changed_bytes;
      ++app.plate.state.content_revision;
      app.plate.state.content_dirty = true;
    }

    app.outer.draw(screen);
    screen.write_text(0, 0, std::to_string(frame), Rgb{200, 200, 200}, Rgb{});
    REQUIRE(app.outer.viewport_rect() == (cropped ? narrow : full));
    REQUIRE(app.plate.rect() == producer);
    REQUIRE(app.incoming.empty());
    CHECK(app.plate.submissions.size() == (frame > first_ack ? 1u : 0u));
    const auto encoded_before = app.plate.encoded_borrows.size();
    const auto raw_before = app.plate.borrows.size();
    app.collect(app.outer);

    // An extra call can leave the wire unchanged if the bytes are available.
    const bool new_content = frame == 0 || frame == 5;
    CHECK(app.plate.encoded_borrows.size() ==
          encoded_before + (new_content ? 1u : 0u));
    CHECK(app.plate.borrows.size() == raw_before);
    CHECK(app.plate.submissions.size() == (pending_initial ? 0u
                                           : frame == 6    ? 2u
                                                           : 1u));
    CHECK(app.plate.state.content_dirty == (pending_initial || frame == 5));
    CHECK(screen.text_at(10, 1) == (pending_initial ? "Q" : ""));
  };

  app.set_frame_observer([&](const FrameObservation& observation) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    CHECK(observation.output_accepted == app.sink.accepted.back());
    REQUIRE(app.sink.accepted.back() == (!refuse || frame != 2));
    const auto& wire = app.sink.writes.back();
    const bool new_content = frame == 0 || frame == 5;
    const auto chunks = tfsupport::transmit_chunks(tfsupport::apcs(wire));
    if (new_content) {
      REQUIRE(chunks.size() == 1);
      CHECK(key_value(chunks[0], "q") == "0");
      CHECK(key_value(chunks[0], "f") == "32");
      CHECK(key_value(chunks[0], "o") == "z");
      CHECK(key_value(chunks[0], "s") == "2");
      CHECK(key_value(chunks[0], "v") == "1");
      const auto id = key_value(chunks[0], "i");
      REQUIRE_FALSE(id.empty());
      if (frame == 0) {
        CHECK(key_value(chunks[0], "a") == "t");
        root_id = static_cast<std::uint32_t>(std::stoul(id));
        REQUIRE(root_id != 0);
        receipt = "\033_Gi=" + id + ";OK\033\\";
      } else {
        CHECK(key_value(chunks[0], "a") == "f");
        CHECK(key_value(chunks[0], "r") == "1");
        CHECK(key_value(chunks[0], "X") == "1");
        CHECK(id == std::to_string(root_id));
      }
      const auto bytes = frame == 0 ? original_bytes : changed_bytes;
      CHECK(tfsupport::reassemble(wire) ==
            std::vector<std::byte>(bytes.begin(), bytes.end()));
    } else {
      CHECK(chunks.empty());
    }
    CHECK(tfsupport::data_deletes_of(wire, root_id) == 0);
    const bool retires_prior =
        frame == 4 || (!delayed && (frame == 2 || (frame == 3 && refuse)));
    CHECK(tfsupport::placement_deletes_of(wire, root_id) ==
          (retires_prior ? 1 : 0));

    const auto places = tfsupport::placements(wire);
    const bool cropped = frame == 2 || frame == 3;
    const bool places_now = (frame == 1 && !delayed) || frame == 2 ||
                            (frame == 3 && refuse) || frame == 4;
    CHECK(places.size() == (places_now ? 1u : 0u));
    if (places_now && places.size() == 1) {
      const int columns = cropped ? 1 : 2;
      CHECK(key_value(places[0], "i") == std::to_string(root_id));
      CHECK(key_value(places[0], "c") == std::to_string(columns));
      CHECK(key_value(places[0], "r") == "1");
      CHECK(key_value(places[0], "z") == "2");
      check_crop(places[0], {0, 0, columns, 1});
      CHECK(wire.find("\033[2;11H\033_Ga=p") != std::string::npos);
    }

    // The next frame consumes the pushed size before pumping terminal input.
    if (pushed && frame == 1) REQUIRE(app.set_size({11, 8}));
    if (pushed && frame == 3) REQUIRE(app.set_size({12, 8}));
    if (frame + 1 == first_ack || frame == 5) app.incoming = receipt;
  });
  auto selected = std::make_unique<KittyDriver>();
  selected->set_placement_mode(KittyDriver::PlacementMode::Classic);
  app.run(7, std::move(selected));

  REQUIRE(app.sink.writes.size() == 8); // Seven frames, then shutdown.
  CHECK(app.plate.encoded_borrows == std::vector<Rect>{producer, producer});
  CHECK(app.plate.borrows.empty());
  CHECK(app.plate.submissions == std::vector<std::pair<Rect, std::uint64_t>>{
                                     {producer, 7}, {producer, 8}});
  REQUIRE(app.errors.size() == (refuse ? 1u : 0u));
  if (refuse) CHECK(app.errors.front().source == "sink");
}

TEST_CASE(
    "ScrollView retries a raster preference without repinning a fixed image",
    "[scrollview][pixels][scrollview-resident-resize]") {
  ScrollPixelApp app;
  constexpr Rect producer{0, 0, 3, 1};
  app.plate.art = tfsupport::solid(6, 2, Pixel{110, 70, 40, 255});
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  app.outer.set_geometry({10, 1, 3, 1});
  REQUIRE(app.set_size({12, 8, 96, 128}));
  app.paint = [&](Screen& screen, int frame) {
    CAPTURE(frame);
    REQUIRE(screen.cols() == 12);
    REQUIRE(screen.rows() == 8);
    app.sink.refuse = frame == 1;
    app.outer.draw(screen);
    app.collect(app.outer);
    CHECK(app.plate.borrows.size() ==
          static_cast<std::size_t>(std::min(frame + 1, 3)));
    screen.write_text(0, 0, std::to_string(frame), Rgb{}, Rgb{});
    if (frame == 0) REQUIRE(app.set_size({12, 8, 120, 160}));
    // A different terminal measurement can round to the same cell pixels.
    if (frame == 2) REQUIRE(app.set_size({12, 8, 121, 161}));
  };
  auto selected = std::make_unique<KittyDriver>();
  selected->set_placement_mode(KittyDriver::PlacementMode::Classic);
  app.run(5, std::move(selected));

  CHECK(app.plate.borrows ==
        std::vector<std::pair<Rect, Extent>>{
            {producer, {24, 16}}, {producer, {30, 20}}, {producer, {30, 20}}});
  CHECK(app.plate.submissions ==
        std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
  REQUIRE(app.sink.accepted ==
          std::vector<bool>{true, false, true, true, true, true});
  const auto& initial = app.sink.writes.front();
  REQUIRE(tfsupport::total_data_transmits(initial) == 1);
  const auto places = tfsupport::placements(initial);
  REQUIRE(places.size() == 1);
  check_crop(places.front(), {0, 0, 4, 2});
  const auto id = key_value(places.front(), "i");
  const auto root_id = static_cast<std::uint32_t>(std::stoul(id));
  for (std::size_t frame = 1; frame < 5; ++frame) {
    CAPTURE(frame);
    const auto& wire = app.sink.writes[frame];
    CHECK(tfsupport::total_data_transmits(wire) == 0);
    CHECK(tfsupport::data_deletes_of(wire, root_id) == 0);
    for (const auto& placement : tfsupport::placements(wire)) {
      CHECK(key_value(placement, "i") == id);
      check_crop(placement, {0, 0, 4, 2});
    }
  }
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().source == "sink");
}

TEST_CASE("ScrollView retries a same-size raw edit after a delayed indirect OK",
          "[scrollview][pixels][scrollview-resident-resize]") {
  struct Lease final : ImageTransferLease {
    auto medium() const noexcept -> ImageTransferMedium override {
      return ImageTransferMedium::SharedMemory;
    }
    auto locator() const noexcept -> std::string_view override {
      return "/termforge-test-raster";
    }
  };
  struct Transport final : ImageTransport {
    auto stage(std::span<const std::byte>)
        -> std::expected<std::unique_ptr<ImageTransferLease>,
                         ErrorEvent> override {
      return std::make_unique<Lease>();
    }
  };

  constexpr Rect producer{0, 0, 3, 1};
  constexpr Pixel initial{110, 70, 40, 255};
  constexpr Pixel updated{20, 130, 50, 255};
  const Image replacement = tfsupport::solid(6, 2, updated);
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(6, 2, initial);
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  app.outer.set_geometry({10, 1, 3, 1});
  REQUIRE(app.set_size({12, 8, 96, 128}));
  app.observe_resize = [&](const ResizeEvent& size) {
    if (size.cell_pixels == Extent{10, 20}) app.plate.art = replacement;
  };
  app.paint = [&](Screen& screen, int frame) {
    app.sink.refuse = frame == 2;
    app.outer.draw(screen);
    app.collect(app.outer);
    CHECK(app.plate.state.content_dirty == (frame < 2));
  };
  std::string id;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    REQUIRE(observed.output_accepted == (frame != 2));
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    CHECK(app.sink.accepted.back() == observed.output_accepted);
    const auto& wire = app.sink.writes.back();
    const auto uploads = tfsupport::transmit_chunks(tfsupport::apcs(wire));
    if (frame == 0) {
      REQUIRE(uploads.size() == 1);
      CHECK(key_value(uploads[0], "a") == "t");
      CHECK(key_value(uploads[0], "t") == "s");
      CHECK(key_value(uploads[0], "q") == "0");
      CHECK(key_value(uploads[0], "s") == "6");
      CHECK(key_value(uploads[0], "v") == "2");
      id = key_value(uploads[0], "i");
      REQUIRE_FALSE(id.empty());
      REQUIRE(app.set_size({12, 8, 120, 160}));
      app.incoming = "\033_Gi=" + id + ",p=1;OK\033\\";
    } else if (frame == 1) {
      app.incoming = "\033_Gi=" + id + ";OK\033\\";
    }

    const auto places = tfsupport::placements(wire);
    if (frame < 2 || frame == 4) {
      CHECK(places.empty());
      if (frame != 0) CHECK(uploads.empty());
    } else {
      REQUIRE(places.size() == 1);
      CHECK(key_value(places[0], "i") == id);
      check_crop(places[0], {0, 0, 4, 2});
      CHECK(uploads.size() == 1);
      if (uploads.size() == 1) {
        CHECK(key_value(uploads[0], "a") == "f");
        CHECK(key_value(uploads[0], "r") == "1");
        CHECK(key_value(uploads[0], "X") == "1");
        CHECK(key_value(uploads[0], "i") == id);
        CHECK(key_value(uploads[0], "s") == "6");
        CHECK(key_value(uploads[0], "v") == "2");
      }
      const auto pixels = std::as_bytes(replacement.pixels());
      CHECK(tfsupport::reassemble(wire) ==
            std::vector<std::byte>(pixels.begin(), pixels.end()));
    }
    CHECK(tfsupport::data_deletes_of(
              wire, static_cast<std::uint32_t>(std::stoul(id))) == 0);
  });
  auto selected = std::make_unique<KittyDriver>();
  selected->set_placement_mode(KittyDriver::PlacementMode::Classic);
  selected->set_image_transport(std::make_shared<Transport>());
  app.run(5, std::move(selected));

  CHECK(app.plate.borrows ==
        std::vector<std::pair<Rect, Extent>>{
            {producer, {24, 16}}, {producer, {30, 20}}, {producer, {30, 20}}});
  CHECK(app.plate.submissions ==
        std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().source == "sink");
}

TEST_CASE(
    "ScrollView clips Exact with measured cell geometry and an atlas offset",
    "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.plate.placement.fit = PlacementFit::Exact;
  app.plate.placement.source = PixelRect{20, 10, 27, 36};
  app.plate.placement.pixel_offset = {3, 5};
  bool clip_left = true;
  SECTION("both leading cells are clipped") {
  }
  SECTION("the unclipped horizontal offset is preserved") {
    clip_left = false;
    app.outer.set_geometry({0, 1, 6, 4});
  }
  app.paint = [&](Screen& screen, int) {
    app.outer.draw(screen);
    app.collect(app.outer);
  };
  auto selected = std::make_unique<KittyDriver>();
  selected->set_cell_pixel_size({8, 16});
  app.run(1, std::move(selected));

  REQUIRE(app.sink.writes.size() >= 1);
  const auto placed = tfsupport::placements(app.sink.writes[0]);
  REQUIRE(placed.size() == 1);
  check_crop(placed[0],
             clip_left ? PixelRect{33, 21, 14, 25} : PixelRect{20, 21, 27, 25});
  CHECK_FALSE(tfsupport::has_key(placed[0], "c"));
  CHECK_FALSE(tfsupport::has_key(placed[0], "r"));
  CHECK(key_value(placed[0], "X") == (clip_left ? "" : "3"));
  CHECK_FALSE(tfsupport::has_key(placed[0], "Y"));
  tfsupport::TerminalGrid grid(12, 8);
  grid.feed(app.sink.writes[0]);
  CHECK(grid.at(1, 2).text == " ");
  CHECK(grid.at(clip_left ? 2 : 4, 2).text == "Q");
  CHECK(grid.at(1, 3).text == "Q");
}

TEST_CASE("ScrollView preflights unsupported partial placements",
          "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.plate.placement = {};
  auto selected = std::make_unique<KittyDriver>();
  SECTION("Unicode placeholders cannot crop") {
    selected->set_placement_mode(
        KittyDriver::PlacementMode::UnicodePlaceholders);
  }
  SECTION("partially visible Stretch has a sub-cell offset") {
    app.plate.placement.pixel_offset = {1, 1};
  }
  SECTION("Exact cell geometry is unknown") {
    app.plate.placement.fit = PlacementFit::Exact;
  }
  app.paint = [&](Screen& screen, int) {
    app.outer.draw(screen);
    app.collect(app.outer);
    CHECK(screen.text_at(0, 1) == "Q");
    CHECK(screen.text_at(2, 4) == "Q");
  };
  app.run(3, std::move(selected));
  CHECK(app.plate.borrows.empty());
  CHECK(app.plate.encoded_borrows.empty());
  CHECK(app.plate.submissions.empty());
  REQUIRE(app.sink.writes.size() == 3);
  for (const auto& wire : app.sink.writes)
    CHECK(tfsupport::apcs(wire).empty());
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
}

TEST_CASE(
    "ScrollView keeps later persistent ordinals when an earlier crop hides",
    "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.outer.set_geometry({0, 1, 6, 4});
  REQUIRE(app.outer.set_offset(0));
  app.paint = [&](Screen& screen, int frame) {
    if (frame == 1) REQUIRE(app.outer.set_offset(1));
    app.outer.draw(screen);
    app.collect(app.outer);
  };
  app.run(2);

  REQUIRE(app.sink.writes.size() == 3);
  const auto first = tfsupport::placements(app.sink.writes[0]);
  const auto moved = tfsupport::placements(app.sink.writes[1]);
  REQUIRE(first.size() == 2);
  REQUIRE(moved.size() == 1);
  CHECK(key_value(first[0], "i") != key_value(first[1], "i"));
  CHECK(key_value(moved[0], "i") == key_value(first[1], "i"));
  const auto first_id =
      static_cast<std::uint32_t>(std::stoul(key_value(first[0], "i")));
  CHECK(tfsupport::data_deletes_of(app.sink.writes[1], first_id) == 1);
  CHECK(tfsupport::total_data_transmits(app.sink.writes[1]) == 0);
  CHECK(app.plate.borrows.size() == 2);
  CHECK(app.plate.submissions.size() == 2);
}

TEST_CASE("ScrollView rejects a stale physical clip and a malformed scratch",
          "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.paint = [&](Screen& screen, int frame) {
    if (frame == 0) {
      Screen small(2, 3);
      app.outer.draw(small);
      REQUIRE_FALSE(app.outer.viewport_rect().empty());
    } else {
      app.plate.malformed_scratch = true;
      app.outer.draw(screen);
      REQUIRE_FALSE(app.outer.viewport_rect().empty());
    }
    app.collect(app.outer);
  };
  app.run(2);
  CHECK(app.plate.enumerations == 0);
  CHECK(app.plate.borrows.empty());
  CHECK(app.plate.encoded_borrows.empty());
  CHECK(app.plate.submissions.empty());
  REQUIRE(app.sink.writes.size() == 2);
  for (const auto& wire : app.sink.writes)
    CHECK(tfsupport::apcs(wire).empty());
}

TEST_CASE("ScrollView keeps a refused crop's cells when Kitty has no free pin",
          "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.paint = [&](Screen& screen, int frame) {
    if (frame == 0) app.reserve_pins();
    app.outer.draw(screen);
    // Keep the Grid sentinel off the scrollbar row. The support decoder
    // does not count the bar's Unicode glyphs as terminal columns.
    screen.write_text(4, 6, "S", Rgb{}, Rgb{});
    app.collect(app.outer);
  };
  app.run(3);
  REQUIRE(app.sink.writes.size() == 4);
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors[0].severity == Severity::Warning);
  CHECK(app.errors[0].source == "kitty");
  CHECK(app.plate.submissions.empty());
  tfsupport::TerminalGrid grid(12, 8);
  for (int frame = 0; frame < 3; ++frame) {
    CAPTURE(frame);
    CHECK(tfsupport::placements(app.sink.writes[frame]).empty());
    grid.feed(app.sink.writes[frame]);
    for (int y = 1; y < 5; ++y)
      for (int x = 0; x < 3; ++x)
        CHECK(grid.at(x, y).text == "Q");
    CHECK(grid.at(4, 6).text == "S");
  }
}

TEST_CASE(
    "ScrollView opaque retry acknowledges the accepted producer rectangle",
    "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.plate.opaque = true;
  bool newer_revision = false;
  SECTION("the submitted revision still owns the content") {
  }
  SECTION("a newer revision remains dirty") {
    newer_revision = true;
  }
  app.paint = [&](Screen& screen, int frame) {
    app.sink.refuse = frame == 0;
    if (frame == 1) REQUIRE(app.outer.set_offset(2));
    if (frame == 2) {
      REQUIRE(app.plate.submissions.empty());
      REQUIRE(app.outer.set_offset(1));
      const auto ids = tfsupport::ids_named(app.sink.writes[1]);
      REQUIRE(ids.size() == 1);
      app.incoming = "\033_Gi=" + std::to_string(*ids.begin()) + ";OK\033\\";
      if (newer_revision) {
        ++app.plate.state.content_revision;
        app.plate.opaque_bytes[0] = std::byte{4};
      }
    }
    app.outer.draw(screen);
    app.collect(app.outer);
    if (frame < 3) CHECK(screen.text_at(0, 1) == "Q");
  };
  app.run(4);
  REQUIRE(app.sink.writes.size() == 5);
  CHECK(app.sink.accepted == std::vector<bool>{false, true, true, true, true});
  CHECK(app.plate.borrows.empty());
  REQUIRE(app.plate.encoded_borrows.size() == (newer_revision ? 3 : 2));
  CHECK(app.plate.encoded_borrows[0] == Rect{-2, -1, 8, 6});
  CHECK(app.plate.encoded_borrows[1] == Rect{-2, -2, 8, 6});
  CHECK(tfsupport::total_data_transmits(app.sink.writes[0]) == 1);
  CHECK(tfsupport::total_data_transmits(app.sink.writes[1]) == 1);
  CHECK(tfsupport::total_data_transmits(app.sink.writes[2]) == 0);
  CHECK(tfsupport::placements(app.sink.writes[2]).empty());
  const auto placed = tfsupport::placements(app.sink.writes[3]);
  REQUIRE(placed.size() == 1);
  check_crop(placed[0], {40, 20, 30, 40});
  if (newer_revision) {
    CHECK(app.plate.submissions.empty());
    CHECK(app.plate.state.content_dirty);
    CHECK(tfsupport::total_data_transmits(app.sink.writes[3]) == 1);
  } else {
    REQUIRE(app.plate.submissions.size() == 1);
    CHECK(app.plate.submissions[0].first == Rect{-2, -2, 8, 6});
    CHECK(app.plate.submissions[0].second == 7);
    CHECK(tfsupport::total_data_transmits(app.sink.writes[3]) == 0);
  }
}

TEST_CASE("ScrollView refuses coverage that would split authored wide text",
          "[scrollview][pixels]") {
  ScrollPixelApp app;
  app.register_nested();
  app.plate.placement.fit = PlacementFit::Exact;
  app.plate.placement.source = PixelRect{20, 10, 27, 36};
  app.plate.placement.pixel_offset = {3, 5};
  app.paint = [&](Screen& screen, int) {
    app.outer.draw(screen);
    screen.write_text(1, 2, "界", Rgb{200, 200, 200}, Rgb{});
    app.collect(app.outer);
    CHECK(screen.text_at(1, 2) == "界");
    CHECK(screen.text_at(2, 2) == std::string_view{"\0", 1});
    CHECK(screen.text_at(0, 1) == "Q");
  };
  auto selected = std::make_unique<KittyDriver>();
  selected->set_cell_pixel_size({8, 16});
  app.run(2, std::move(selected));
  CHECK(app.plate.submissions.empty());
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors[0].severity == Severity::Warning);
  REQUIRE(app.sink.writes.size() == 2);
  for (const auto& wire : app.sink.writes)
    CHECK(tfsupport::apcs(wire).empty());
}

TEST_CASE("ScrollView keeps authored cells while a new opaque root is pending",
          "[scrollview][pixels][scrollview-opaque-transition]") {
  // Valid 100 by 70 grayscale PNG, matching the producer's declaration.
  constexpr std::array<unsigned char, 78> png{
      0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
      0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x46,
      0x01, 0x00, 0x00, 0x00, 0x00, 0x12, 0xfd, 0x0c, 0xc4, 0x00, 0x00, 0x00,
      0x15, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0x8f, 0x0c, 0x18,
      0x46, 0x79, 0xa3, 0xbc, 0x51, 0xde, 0x10, 0xe7, 0x01, 0x00, 0x67, 0xb1,
      0x8a, 0xa0, 0xd8, 0xaf, 0x23, 0x82, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
      0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
  };
  ScrollPixelApp app;
  app.register_nested();
  app.plate.opaque_art.bytes = std::as_bytes(std::span{png});
  const Rect producer{-2, -1, 8, 6};
  std::string png_id;
  app.paint = [&](Screen& screen, int frame) {
    if (frame == 1) {
      REQUIRE(app.plate.submissions ==
              std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
      REQUIRE_FALSE(app.plate.state.content_dirty);
      app.plate.opaque = true;
      ++app.plate.state.content_revision;
      app.plate.state.content_dirty = true;
    }
    if (frame == 2) {
      REQUIRE(app.plate.submissions.size() == 1);
      CHECK(app.plate.state.content_dirty);
      REQUIRE(app.sink.writes.size() == 2);
      const auto& upload = app.sink.writes[1];
      const auto chunks = tfsupport::transmit_chunks(tfsupport::apcs(upload));
      REQUIRE(chunks.size() == 1);
      CHECK(key_value(chunks[0], "a") == "t");
      CHECK(key_value(chunks[0], "f") == "100");
      CHECK(key_value(chunks[0], "q") == "0");
      CHECK(tfsupport::reassemble(upload) ==
            std::vector<std::byte>(app.plate.opaque_art.bytes.begin(),
                                   app.plate.opaque_art.bytes.end()));
      png_id = key_value(chunks[0], "i");
      REQUIRE_FALSE(png_id.empty());
      // Input is drained on the next frame, after another pending paint.
      app.incoming = "\033_Gi=" + png_id + ";OK\033\\";
    }
    app.outer.draw(screen);
    screen.write_text(4, 6, "S", Rgb{}, Rgb{});
    screen.write_text(5, 6, std::to_string(frame), Rgb{}, Rgb{});
    app.collect(app.outer);
  };
  app.run(5);

  REQUIRE(app.sink.writes.size() == 6); // Five frames, then shutdown.
  CHECK(app.sink.accepted == std::vector<bool>(6, true));
  const auto initial = tfsupport::placements(app.sink.writes[0]);
  REQUIRE(initial.size() == 1);
  const auto raster_id = key_value(initial[0], "i");
  REQUIRE_FALSE(raster_id.empty());
  CHECK(tfsupport::total_data_transmits(app.sink.writes[0]) == 1);
  CHECK(tfsupport::data_deletes_of(
            app.sink.writes[1],
            static_cast<std::uint32_t>(std::stoul(raster_id))) == 1);

  tfsupport::TerminalGrid grid(12, 8);
  grid.feed(app.sink.writes[0]);
  CHECK(grid.at(0, 1).text == " ");
  for (int frame = 1; frame <= 2; ++frame) {
    CAPTURE(frame);
    const auto& wire = app.sink.writes[frame];
    CHECK(tfsupport::placements(wire).empty());
    grid.feed(wire);
    CHECK(grid.at(0, 1).text == "Q");
    CHECK(grid.at(2, 1).text == "Q");
    CHECK(grid.at(4, 6).text == "S");
  }
  CHECK(tfsupport::total_data_transmits(app.sink.writes[2]) == 0);
  const auto placed = tfsupport::placements(app.sink.writes[3]);
  REQUIRE(placed.size() == 1);
  CHECK(key_value(placed[0], "i") == png_id);
  check_crop(placed[0], {40, 20, 30, 40});
  CHECK(app.sink.writes[3].find("\033[2;1H\033_Ga=p") != std::string::npos);
  CHECK(tfsupport::total_data_transmits(app.sink.writes[3]) == 0);
  CHECK(tfsupport::apcs(app.sink.writes[4]).empty());
  CHECK(app.plate.encoded_borrows == std::vector<Rect>{producer, producer});
  CHECK(app.plate.borrows.size() == 1);
  CHECK(app.plate.submissions == std::vector<std::pair<Rect, std::uint64_t>>{
                                     {producer, 7}, {producer, 8}});
  CHECK_FALSE(app.plate.state.content_dirty);
  CHECK(app.errors.empty());
}

TEST_CASE("ScrollView skips borrowing an explicitly cropped Exact image "
          "outside the viewport",
          "[scrollview][pixels][scrollview-empty-exact]") {
  ScrollPixelApp app;
  app.register_nested();
  app.plate.placement.fit = PlacementFit::Exact;
  app.plate.placement.source = PixelRect{20, 10, 8, 16};
  app.plate.state.content_dirty = false;
  app.paint = [&](Screen& screen, int frame) {
    if (frame == 2) {
      CHECK(app.plate.encoded_borrows.size() == 0);
      CHECK(app.plate.borrows.size() == 0);
      CHECK(app.plate.submissions.empty());
      // Extend one pixel past each clipped edge to enter the viewport.
      app.plate.placement.source = PixelRect{20, 10, 17, 17};
    }
    app.outer.draw(screen);
    screen.write_text(4, 6, std::to_string(frame), Rgb{}, Rgb{});
    app.collect(app.outer);
  };
  auto selected = std::make_unique<KittyDriver>();
  selected->set_cell_pixel_size({8, 16});
  app.run(3, std::move(selected));

  REQUIRE(app.sink.writes.size() == 4);
  CHECK(app.sink.accepted == std::vector<bool>(4, true));
  tfsupport::TerminalGrid grid(12, 8);
  for (int frame = 0; frame < 2; ++frame) {
    CAPTURE(frame);
    const auto& wire = app.sink.writes[frame];
    CHECK(tfsupport::placements(wire).empty());
    CHECK(tfsupport::total_data_transmits(wire) == 0);
    grid.feed(wire);
    CHECK(grid.at(0, 1).text == "Q");
    CHECK(grid.at(2, 1).text == "Q");
  }
  const auto& wire = app.sink.writes[2];
  CHECK(tfsupport::total_data_transmits(wire) == 1);
  const auto placed = tfsupport::placements(wire);
  REQUIRE(placed.size() == 1);
  check_crop(placed[0], {36, 26, 1, 1});
  CHECK(wire.find("\033[2;1H\033_Ga=p") != std::string::npos);
  grid.feed(wire);
  CHECK(grid.at(0, 1).text == " ");
  CHECK(grid.at(1, 1).text == "Q");
  const Rect producer{-2, -1, 8, 6};
  CHECK(app.plate.encoded_borrows == std::vector<Rect>{producer});
  REQUIRE(app.plate.borrows.size() == 1);
  CHECK(app.plate.borrows[0].first == producer);
  CHECK(app.plate.submissions ==
        std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
  CHECK(app.errors.empty());
}

namespace {

struct OverlappingPixelLeaf final : Widget {
  Image broad = tfsupport::solid(2, 1, Pixel{110, 70, 40, 255});
  Image narrow = tfsupport::solid(1, 1, Pixel{60, 90, 140, 255});
  bool supply_broad{false};
  bool paint_wide{false};
  bool narrow_dirty{true};
  int broad_borrows{0};
  int narrow_borrows{0};
  std::vector<Rect> submissions;

  auto draw(Screen& screen) -> void override {
    const auto r = rect();
    screen.write_text(r.x, r.y, paint_wide ? "界" : "QQ", {210, 90, 40},
                      {20, 30, 50}, Attr::Bold);
  }

  auto pixel_regions() -> std::vector<Rect> override {
    const auto r = rect();
    return {r, {r.x + 1, r.y, 1, 1}};
  }

  auto pixel_region_state(Rect region) const noexcept
      -> PixelRegionState override {
    return {PixelRegionMode::Persistent, region.w == 2 || narrow_dirty, 1};
  }

  auto draw_pixels(Rect region, Extent) -> const Image* override {
    if (region.w == 2) {
      ++broad_borrows;
      return supply_broad ? &broad : nullptr;
    }
    ++narrow_borrows;
    return &narrow;
  }

  auto pixel_region_submitted(Rect region) noexcept -> void override {
    submissions.push_back(region);
    if (region.w == 1) narrow_dirty = false;
  }
};

} // namespace

TEST_CASE("ScrollView keeps a wide glyph intact on overlapping pin refusal",
          "[scrollview][pixels][scrollview-wide-overlap]") {
  bool wide = false;
  SECTION("the cached placement would split the authored glyph") {
    wide = true;
  }
  SECTION("the overlap has two independent ASCII cells") {
  }

  const Rect narrow_region{1, 0, 1, 1};
  const std::string_view continuation{"\0", 1};
  OverlappingPixelLeaf leaf;
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&leaf, {0, 0, 2, 1}}}));
  app.outer.set_geometry({0, 0, 2, 1});

  auto selected = std::make_unique<KittyDriver>();
  auto& kitty = *selected;
  const auto capacity = kitty.max_pinned_images();
  REQUIRE(capacity > 1);
  Screen* painted = nullptr;
  std::array<Cell, 2> authored;
  app.paint = [&](Screen& screen, int frame) {
    painted = &screen;
    if (frame == 1) {
      REQUIRE(kitty.residency().pinned_images == 1);
      REQUIRE(leaf.submissions == std::vector<Rect>{narrow_region});
      REQUIRE_FALSE(leaf.narrow_dirty);
      for (std::size_t i = 1; i < capacity; ++i)
        REQUIRE(kitty.pin_image(leaf.narrow));
    }
    leaf.supply_broad = frame == 1;
    leaf.paint_wide = wide && frame == 1;
    app.outer.draw(screen);
    if (frame == 1) {
      REQUIRE(screen.text_at(0, 0) == (wide ? "界" : "Q"));
      REQUIRE(screen.text_at(1, 0) == (wide ? continuation : "Q"));
      authored = {screen.at(0, 0), screen.at(1, 0)};
    }
    screen.write_text(0, 1, std::to_string(frame), Rgb{}, Rgb{});
    app.collect(app.outer);
  };
  app.set_frame_observer([&](const FrameObservation& observation) {
    REQUIRE(observation.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    if (app.frame != 2) return;
    REQUIRE(kitty.residency().pinned_images == capacity);
    CHECK(painted->text_at(0, 0) == (wide ? "界" : "Q"));
    CHECK(painted->at(0, 0) == authored[0]);
    if (wide) {
      CHECK(painted->text_at(1, 0) == continuation);
      CHECK(painted->at(1, 0) == authored[1]);
    } else {
      CHECK(painted->at(1, 0) == Cell{});
    }
  });
  app.run(3, std::move(selected));

  REQUIRE(app.sink.writes.size() == 4); // Three frames, then shutdown.
  CHECK(app.sink.accepted == std::vector<bool>(4, true));
  const auto first = tfsupport::placements(app.sink.writes[0]);
  REQUIRE(first.size() == 1);
  const auto id =
      static_cast<std::uint32_t>(std::stoul(key_value(first[0], "i")));
  CHECK(app.sink.writes[0].find("\033[1;2H\033_Ga=p") != std::string::npos);
  CHECK(tfsupport::total_data_transmits(app.sink.writes[0]) == 1);

  const auto& refused_frame = app.sink.writes[1];
  CHECK(tfsupport::total_data_transmits(refused_frame) ==
        static_cast<int>(capacity - 1));
  CHECK(tfsupport::placements(refused_frame).empty());
  CHECK(tfsupport::data_deletes_of(refused_frame, id) == 0);
  CHECK(tfsupport::placement_deletes_of(refused_frame, id) == (wide ? 1 : 0));
  CHECK(tfsupport::placements_of(app.sink.writes[2], id) == (wide ? 1 : 0));
  CHECK(tfsupport::total_data_transmits(app.sink.writes[2]) == 0);
  if (wide) CHECK(refused_frame.find("界") != std::string::npos);

  CHECK(leaf.broad_borrows == 3);
  CHECK(leaf.narrow_borrows == 1);
  CHECK(leaf.submissions == std::vector<Rect>{narrow_region});
  REQUIRE(std::ranges::any_of(app.errors, [](const ErrorEvent& error) {
    return error.severity == Severity::Warning && error.source == "kitty" &&
           error.message.starts_with("pin_image:") &&
           error.message.find("application-resident ids are unavailable") !=
               std::string::npos;
  }));
}

TEST_CASE("ScrollView repairs refused cells across ordinary pixel regions",
          "[scrollview][pixels][scrollview-mixed-overlap]") {
  bool wide = false;
  bool ordinary_covers = false;
  bool repaint = false;
  SECTION("both pins refuse over a wide glyph") {
    wide = true;
  }
  SECTION("both pins refuse over independent ASCII cells") {
  }
  SECTION("an ordinary image covers one independent ASCII cell") {
    ordinary_covers = true;
  }
  SECTION("an ordinary image covers one cell of the wide glyph") {
    wide = true;
    ordinary_covers = true;
  }

  SECTION("application paint replaces a cell after both collections") {
    wide = true;
    repaint = true;
  }

  const Rect broad{0, 0, 2, 1};
  const Rect narrow{1, 0, 1, 1};
  const std::string_view continuation{"\0", 1};
  for (const bool viewport_first : {true, false}) {
    CAPTURE(viewport_first);
    ScrollPixelApp app;
    app.plate.art = tfsupport::solid(2, 1, Pixel{100, 60, 30, 255});
    app.control.art = tfsupport::solid(1, 1, Pixel{60, 90, 140, 255});
    if (ordinary_covers) app.control.state.mode = PixelRegionMode::Immediate;
    REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&app.plate, broad}}));
    app.outer.set_geometry(broad);
    app.control.set_geometry(narrow);

    auto selected = std::make_unique<KittyDriver>();
    auto& kitty = *selected;
    const auto capacity = kitty.max_pinned_images();
    REQUIRE(capacity > 1);
    Screen* painted = nullptr;
    std::array<Cell, 2> authored;
    Cell repainted;
    int observed = 0;
    app.paint = [&](Screen& screen, int frame) {
      // The loop dispatches frame-zero image diagnostics at the next input
      // pass.
      if (frame != 0) return;
      app.reserve_pins();
      app.control.draw(screen);
      app.outer.draw(screen);
      screen.write_text(0, 0, wide ? "界" : "QR", {210, 90, 40}, {20, 30, 50},
                        Attr::Bold);
      painted = &screen;
      REQUIRE(screen.text_at(0, 0) == (wide ? "界" : "Q"));
      REQUIRE(screen.text_at(1, 0) == (wide ? continuation : "R"));
      authored = {screen.at(0, 0), screen.at(1, 0)};
      if (viewport_first) {
        app.collect(app.outer);
        app.collect(app.control);
      } else {
        app.collect(app.control);
        app.collect(app.outer);
      }
      const Screen& collected = screen;
      REQUIRE(collected.at(0, 0) == Cell{});
      REQUIRE(collected.at(1, 0) == Cell{});
      if (repaint) {
        screen.write_text(1, 0, "S", {120, 140, 160}, {40, 70, 90},
                          Attr::Underline);
        repainted = collected.at(1, 0);
      }
    };
    app.set_frame_observer([&](const FrameObservation& observation) {
      ++observed;
      REQUIRE(observation.output_accepted);
      REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
      if (app.frame != 1) return;
      REQUIRE(kitty.residency().pinned_images == capacity);
      CHECK(app.plate.submissions.empty());
      CHECK(app.control.submissions.empty());
      if (wide && (ordinary_covers || repaint)) {
        CHECK(painted->at(0, 0) == Cell{});
      } else {
        CHECK(painted->at(0, 0) == authored[0]);
        CHECK(painted->text_at(0, 0) == (wide ? "界" : "Q"));
      }
      if (repaint) {
        CHECK(painted->at(1, 0) == repainted);
        CHECK(painted->text_at(1, 0) == "S");
      } else if (ordinary_covers) {
        CHECK(painted->at(1, 0) == Cell{});
      } else {
        CHECK(painted->at(1, 0) == authored[1]);
        CHECK(painted->text_at(1, 0) == (wide ? continuation : "R"));
      }
    });
    app.run(2, std::move(selected));

    REQUIRE(observed == 2);
    REQUIRE(app.sink.writes.size() == 3); // Two frames and shutdown.
    CHECK(app.sink.accepted == std::vector<bool>{true, true, true});
    CHECK(app.plate.submissions.empty());
    CHECK(app.control.submissions.empty());
    CHECK(app.plate.borrows.size() == 1);
    CHECK(app.control.borrows.size() == 1);
    const auto refusals =
        std::ranges::count_if(app.errors, [](const auto& error) {
          return error.severity == Severity::Warning &&
                 error.source == "kitty" &&
                 error.message.starts_with("pin_image:") &&
                 error.message.find(
                     "application-resident ids are unavailable") !=
                     std::string::npos;
        });
    const auto expected_refusals = ordinary_covers ? 1 : 2;
    CHECK(refusals == expected_refusals);
    CHECK(app.errors.size() == static_cast<std::size_t>(expected_refusals));

    const auto& wire = app.sink.writes.front();
    CHECK(tfsupport::total_data_transmits(wire) ==
          static_cast<int>(capacity) + (ordinary_covers ? 1 : 0));
    const auto placed = tfsupport::placements(wire);
    REQUIRE(placed.size() == (ordinary_covers ? 1u : 0u));
    if (ordinary_covers) {
      CHECK(key_value(placed.front(), "c") == "1");
      CHECK(key_value(placed.front(), "r") == "1");
      CHECK(wire.find("\033[1;2H\033_Ga=p") != std::string::npos);
    }
    if (wide)
      CHECK((wire.find("界") != std::string::npos) ==
            !(ordinary_covers || repaint));
  }
}

TEST_CASE("ScrollView distinguishes an authored blank from a speculative blank",
          "[scrollview][pixels][scrollview-authored-blank]") {
  bool repainted = false;
  SECTION("a later viewport draw is followed by an explicit Cell blank") {
    repainted = true;
  }
  SECTION("the earlier collection's blank receives no paint") {
  }

  const Rect viewport{0, 0, 2, 1};
  const Rect ordinary{1, 0, 1, 1};
  const Cell defaults;
  const auto rgb = [](Rgb color) {
    return (static_cast<int>(color.r) << 16) |
           (static_cast<int>(color.g) << 8) | static_cast<int>(color.b);
  };
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(2, 1, Pixel{100, 60, 30, 255});
  app.control.art = tfsupport::solid(1, 1, Pixel{60, 90, 140, 255});
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, viewport}}));
  app.outer.set_geometry(viewport);
  app.control.set_geometry(ordinary);

  auto selected = std::make_unique<KittyDriver>();
  auto& kitty = *selected;
  const auto capacity = kitty.max_pinned_images();
  REQUIRE(capacity > 1);
  const Screen* painted = nullptr;
  Cell left;
  Cell old_right;
  int observed = 0;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) return;
    app.reserve_pins();
    app.outer.draw(screen);
    app.control.draw(screen);
    screen.write_text(1, 0, "R", {210, 90, 40}, {20, 30, 50}, Attr::Bold);
    painted = &screen;
    left = painted->at(0, 0);
    old_right = painted->at(1, 0);
    REQUIRE(screen.text_at(0, 0) == "Q");
    REQUIRE(screen.text_at(1, 0) == "R");
    // Take the same mutable reference in both histories before collection.
    Cell& right = screen.at(1, 0);
    app.collect(app.control);
    REQUIRE(right == defaults);
    if (repainted) {
      app.outer.draw(screen);
      REQUIRE(screen.text_at(1, 0) == "Q");
      right = Cell{};
    }
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(painted->at(0, 0) == left);
    REQUIRE(right == defaults);
    REQUIRE(screen.text_at(1, 0).empty());
    app.collect(app.outer);
    REQUIRE(painted->at(0, 0) == defaults);
    REQUIRE(right == defaults);
  };
  app.set_frame_observer([&](const FrameObservation& observation) {
    ++observed;
    REQUIRE(observation.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    if (app.frame != 1) return;
    CHECK(kitty.residency().pinned_images == capacity);
    CHECK(app.plate.submissions.empty());
    CHECK(app.control.submissions.empty());
    CHECK(painted->text_at(0, 0) == "Q");
    CHECK(painted->at(0, 0) == left);
    CHECK(painted->text_at(1, 0) == (repainted ? "" : "R"));
    CHECK(painted->at(1, 0) == (repainted ? defaults : old_right));
  });
  app.run(2, std::move(selected));

  CHECK(observed == 2);
  REQUIRE(app.sink.writes.size() == 3); // Two frames, then shutdown.
  CHECK(app.sink.accepted == std::vector<bool>{true, true, true});
  CHECK(app.plate.submissions.empty());
  CHECK(app.control.submissions.empty());
  CHECK(app.plate.borrows.size() == 1);
  CHECK(app.control.borrows.size() == 1);
  REQUIRE(app.errors.size() == 2);
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    CHECK(error.source == "kitty");
    CHECK(error.message.starts_with("pin_image:"));
    CHECK(error.message.find("application-resident ids are unavailable") !=
          std::string::npos);
  }

  const auto& wire = app.sink.writes.front();
  CHECK(tfsupport::total_data_transmits(wire) == static_cast<int>(capacity));
  CHECK(tfsupport::placements(wire).empty());
  CHECK(tfsupport::placements(app.sink.writes[1]).empty());
  tfsupport::TerminalGrid grid(12, 8);
  grid.feed(wire);
  const auto& terminal_left = grid.at(0, 0);
  const auto& terminal_right = grid.at(1, 0);
  const auto& expected_right = repainted ? defaults : old_right;
  CHECK(terminal_left.text == "Q");
  CHECK(terminal_left.fg == rgb(left.fg));
  CHECK(terminal_left.bg == rgb(left.bg));
  CHECK(terminal_left.attrs == left.attrs);
  CHECK(terminal_right.text == (repainted ? " " : "R"));
  CHECK(terminal_right.fg == rgb(expected_right.fg));
  CHECK(terminal_right.bg == rgb(expected_right.bg));
  CHECK(terminal_right.attrs == expected_right.attrs);
}

TEST_CASE("ScrollView checks the live glyph at an integral crop edge",
          "[scrollview][pixels][scrollview-repainted-crop-edge]") {
  bool cleared = true;
  SECTION("a clear followed by a viewport repaint removes the wide glyph") {
  }
  SECTION("the lead and the speculatively blanked continuation are live") {
    cleared = false;
  }

  const Rect producer{0, 0, 2, 1};
  const Rect viewport{0, 0, 1, 1};
  const Rect ordinary{1, 0, 1, 1};
  const std::string_view continuation{"\0", 1};
  const Cell defaults;
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(2, 1, Pixel{100, 60, 30, 255});
  app.control.art = tfsupport::solid(1, 1, Pixel{60, 90, 140, 255});
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  app.outer.set_geometry(viewport);
  app.control.set_geometry(ordinary);

  auto selected = std::make_unique<KittyDriver>();
  auto& kitty = *selected;
  REQUIRE(kitty.max_pinned_images() > 1);
  const Screen* painted = nullptr;
  Cell lead;
  int observed = 0;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) return;
    app.outer.draw(screen);
    app.control.draw(screen);
    screen.write_text(0, 0, "界", {210, 90, 40}, {20, 30, 50}, Attr::Underline);
    painted = &screen;
    lead = painted->at(0, 0);
    REQUIRE(screen.text_at(0, 0) == "界");
    REQUIRE(screen.text_at(1, 0) == continuation);
    app.collect(app.control);
    REQUIRE(painted->at(1, 0) == defaults);
    if (cleared) {
      screen.clear();
      app.outer.draw(screen);
    }
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(app.plate.rect() == producer);
    REQUIRE(screen.text_at(0, 0) == (cleared ? "Q" : "界"));
    REQUIRE(painted->at(1, 0) == defaults);
    app.collect(app.outer);
  };
  app.set_frame_observer([&](const FrameObservation& observation) {
    ++observed;
    REQUIRE(observation.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    if (app.frame != 1) return;
    CHECK(kitty.residency().pinned_images == (cleared ? 2u : 1u));
    CHECK(app.control.submissions ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ordinary, 7}});
    CHECK(painted->at(1, 0) == defaults);
    if (cleared) {
      CHECK(app.plate.submissions ==
            std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
      CHECK(painted->at(0, 0) == defaults);
      CHECK(painted->text_at(0, 0).empty());
    } else {
      CHECK(app.plate.submissions.empty());
      CHECK(painted->at(0, 0) == lead);
      CHECK(painted->text_at(0, 0) == "界");
    }
  });
  app.run(2, std::move(selected));

  CHECK(observed == 2);
  REQUIRE(app.sink.writes.size() == 3); // Two frames, then shutdown.
  CHECK(app.sink.accepted == std::vector<bool>{true, true, true});
  CHECK(app.control.submissions ==
        std::vector<std::pair<Rect, std::uint64_t>>{{ordinary, 7}});
  CHECK(app.control.borrows.size() == 1);
  CHECK(app.plate.borrows.size() == 1);
  CHECK(tfsupport::placements(app.sink.writes[1]).empty());
  if (cleared) {
    CAPTURE(app.errors.empty() ? "" : app.errors.front().message);
    CHECK(app.errors.empty());
    CHECK(app.plate.submissions ==
          std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
  } else {
    CHECK(app.plate.submissions.empty());
    REQUIRE(app.errors.size() == 1);
    CHECK(app.errors[0].severity == Severity::Warning);
    CHECK(app.errors[0].source == "app");
    CHECK(app.errors[0].message ==
          "ScrollView pixel region: crop boundary splits a wide cell glyph");
  }

  const auto& wire = app.sink.writes.front();
  CHECK(tfsupport::total_data_transmits(wire) == (cleared ? 2 : 1));
  const auto placed = tfsupport::placements(wire);
  CHECK(placed.size() == (cleared ? 2u : 1u));
  REQUIRE_FALSE(placed.empty());
  CHECK(key_value(placed.front(), "c") == "1");
  CHECK(key_value(placed.front(), "r") == "1");
  CHECK_FALSE(tfsupport::has_key(placed.front(), "x"));
  CHECK(wire.find("\033[1;2H\033_Ga=p") != std::string::npos);
  if (cleared) {
    CHECK(wire.find("界") == std::string::npos);
    CHECK(wire.find("\033[1;1H\033_Ga=p") != std::string::npos);
    if (placed.size() == 2) {
      check_crop(placed.back(), {0, 0, 1, 1});
      CHECK(key_value(placed.back(), "c") == "1");
      CHECK(key_value(placed.back(), "r") == "1");
      CHECK(key_value(placed.back(), "i") != key_value(placed.front(), "i"));
    }
    tfsupport::TerminalGrid grid(12, 8);
    grid.feed(wire);
    for (int x = 0; x <= 1; ++x) {
      CAPTURE(x);
      const auto& cell = grid.at(x, 0);
      CHECK(cell.text == " ");
      CHECK(cell.fg == 0xE0E0F0);
      CHECK(cell.bg == 0x0A0A14);
      CHECK(cell.attrs == Attr::None);
    }
  } else {
    // TerminalGrid handles ASCII and image placeholders. Use the authoritative
    // Screen and actual output bytes for the wide lead.
    CHECK(wire.find("界") != std::string::npos);
  }
}

TEST_CASE(
    "ScrollView distinguishes a default crop-edge lead from image blanking",
    "[scrollview][pixels][scrollview-default-crop-edge]") {
  bool repaint = true;
  bool clear_lead_with_image = false;
  int crop_x = 0;
  SECTION("an explicit default lead falls outside the earlier image clear") {
  }
  SECTION("a live wide lead still vetoes the crop") {
    repaint = false;
  }
  SECTION("an earlier image clear hides the wide lead at the right edge") {
    repaint = false;
    clear_lead_with_image = true;
  }
  SECTION("an earlier image clear hides the wide lead at the left edge") {
    repaint = false;
    clear_lead_with_image = true;
    crop_x = 1;
  }

  const Rect producer{0, 0, 2, 1};
  const Rect viewport{crop_x, 0, 1, 1};
  const Rect ordinary =
      clear_lead_with_image ? Rect{0, 0, 2, 1} : Rect{1, 0, 1, 1};
  const std::string_view continuation{"\0", 1};
  const Cell defaults;
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(2, 1, Pixel{100, 60, 30, 255});
  app.control.art = tfsupport::solid(ordinary.w, 1, Pixel{60, 90, 140, 255});
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  app.outer.set_geometry(viewport);
  app.control.set_geometry(ordinary);

  auto selected = std::make_unique<KittyDriver>();
  auto& kitty = *selected;
  REQUIRE(kitty.max_pinned_images() > 1);
  const Screen* painted = nullptr;
  Cell wide_lead;
  int observed = 0;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) return;
    app.outer.draw(screen);
    app.control.draw(screen);
    screen.write_text(0, 0, "界", {210, 90, 40}, {20, 30, 50}, Attr::Underline);
    painted = &screen;
    wide_lead = painted->at(0, 0);
    REQUIRE(painted->text_at(0, 0) == "界");
    REQUIRE(painted->text_at(1, 0) == continuation);
    REQUIRE(ordinary.contains(0, 0) == clear_lead_with_image);
    app.collect(app.control);
    REQUIRE(painted->at(1, 0) == defaults);
    REQUIRE(painted->at(0, 0) ==
            (clear_lead_with_image ? defaults : wide_lead));
    if (repaint) {
      screen.clear();
      app.outer.draw(screen);
      REQUIRE(painted->text_at(0, 0) == "Q");
      screen.at(0, 0) = Cell{};
    }
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(app.plate.rect() == producer);
    REQUIRE(painted->at(0, 0) ==
            (repaint || clear_lead_with_image ? defaults : wide_lead));
    REQUIRE(painted->at(1, 0) == defaults);
    app.collect(app.outer);
    CHECK(app.control.submissions.empty());
    CHECK(app.plate.submissions.empty());
  };
  app.set_frame_observer([&](const FrameObservation& observation) {
    ++observed;
    REQUIRE(observation.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    if (app.frame != 1) return;
    CHECK(kitty.residency().pinned_images == (repaint ? 2u : 1u));
    CHECK(app.control.submissions ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ordinary, 7}});
    if (repaint) {
      CHECK(app.plate.submissions ==
            std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
    } else {
      CHECK(app.plate.submissions.empty());
    }
    CHECK(painted->at(0, 0) ==
          (repaint || clear_lead_with_image ? defaults : wide_lead));
    CHECK(painted->at(1, 0) == defaults);
  });
  app.run(2, std::move(selected));

  CHECK(observed == 2);
  // One paint frame, one frame to drain errors, and shutdown.
  REQUIRE(app.sink.writes.size() == 3);
  CHECK(app.sink.accepted == std::vector<bool>{true, true, true});
  CHECK(app.control.submissions ==
        std::vector<std::pair<Rect, std::uint64_t>>{{ordinary, 7}});
  CHECK(app.control.borrows.size() == 1);
  CHECK(app.plate.borrows.size() == 1);
  CHECK(tfsupport::placements(app.sink.writes[1]).empty());

  if (repaint) {
    CAPTURE(app.errors.empty() ? "" : app.errors.front().message);
    CHECK(app.errors.empty());
    CHECK(app.plate.submissions ==
          std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
  } else {
    CHECK(app.plate.submissions.empty());
    REQUIRE(app.errors.size() == 1);
    CHECK(app.errors.front().severity == Severity::Warning);
    CHECK(app.errors.front().source == "app");
    CHECK(app.errors.front().message ==
          "ScrollView pixel region: crop boundary splits a wide cell glyph");
  }

  const auto& wire = app.sink.writes.front();
  CHECK(tfsupport::total_data_transmits(wire) == (repaint ? 2 : 1));
  const auto placed = tfsupport::placements(wire);
  CHECK(placed.size() == (repaint ? 2u : 1u));
  REQUIRE_FALSE(placed.empty());
  CHECK(key_value(placed.front(), "c") == (clear_lead_with_image ? "2" : "1"));
  CHECK(key_value(placed.front(), "r") == "1");
  CHECK_FALSE(tfsupport::has_key(placed.front(), "x"));
  CHECK(wire.find(clear_lead_with_image
                      ? "\033[1;1H\033_Ga=p"
                      : "\033[1;2H\033_Ga=p") != std::string::npos);
  if (repaint) {
    CHECK(wire.find("\033[1;1H\033_Ga=p") != std::string::npos);
    if (placed.size() == 2) {
      check_crop(placed.back(), {0, 0, 1, 1});
      CHECK(key_value(placed.back(), "c") == "1");
      CHECK(key_value(placed.back(), "r") == "1");
      CHECK(key_value(placed.back(), "i") != key_value(placed.front(), "i"));
    }
  }
  if (repaint || clear_lead_with_image) {
    CHECK(wire.find("界") == std::string::npos);
    tfsupport::TerminalGrid grid(12, 8);
    grid.feed(wire);
    for (int x = 0; x < 2; ++x) {
      CAPTURE(x);
      const auto& cell = grid.at(x, 0);
      CHECK(cell.text == " ");
      CHECK(cell.fg == 0xE0E0F0);
      CHECK(cell.bg == 0x0A0A14);
      CHECK(cell.attrs == Attr::None);
    }
  } else {
    CHECK(wire.find("界") != std::string::npos);
  }
}

TEST_CASE("ScrollView crops between sequential repaints of a wide background",
          "[scrollview][pixels][scrollview-live-tail]") {
  bool default_lead = false;
  SECTION("the viewport paints a narrow lead") {
  }
  SECTION("the viewport lead is explicitly reset to default") {
    default_lead = true;
  }

  const Rect producer{0, 0, 2, 1};
  const Rect viewport{0, 0, 1, 1};
  const Rect sibling{1, 0, 1, 1};
  const std::string_view wide{"界\u0301"};
  const std::string_view continuation{"\0", 1};
  const Cell defaults;
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(2, 1, Pixel{100, 60, 30, 255});
  app.control.art = tfsupport::solid(2, 1, Pixel{60, 90, 140, 255});
  app.control.placement.source = PixelRect{1, 0, 1, 1};
  app.control.state.content_revision = 11;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  app.outer.set_geometry(viewport);
  app.control.set_geometry(sibling);
  auto selected = std::make_unique<KittyDriver>();
  auto& kitty = *selected;
  REQUIRE(kitty.max_pinned_images() > 1);

  const Screen* painted = nullptr;
  int observed = 0;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) return;
    painted = &screen;
    REQUIRE(screen.write_text(0, 0, wide, {210, 90, 40}, {20, 30, 50},
                              Attr::Underline) == 2);
    REQUIRE(painted->text_at(0, 0) == wide);
    REQUIRE(painted->text_at(1, 0) == continuation);
    const Cell tail = painted->at(1, 0);

    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(app.plate.rect() == producer);
    REQUIRE(painted->text_at(0, 0) == "Q");
    if (default_lead) screen.at(0, 0) = Cell{};
    REQUIRE(painted->text_at(0, 0) == (default_lead ? "" : "Q"));
    REQUIRE(painted->at(0, 0).blank() == default_lead);
    REQUIRE(painted->at(1, 0) == tail);
    REQUIRE(painted->text_at(1, 0) == continuation);
    app.collect(app.outer);
    CHECK(painted->at(0, 0) == defaults);
    CHECK(painted->at(1, 0) == tail);

    app.control.draw(screen);
    REQUIRE(painted->text_at(1, 0) == "Q");
    app.collect(app.control);
    CHECK(painted->at(1, 0) == defaults);
    CHECK(app.plate.submissions.empty());
    CHECK(app.control.submissions.empty());
  };
  app.set_frame_observer([&](const FrameObservation& observation) {
    ++observed;
    REQUIRE(observation.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    if (app.frame != 1) return;
    CHECK(kitty.residency().pinned_images == 2);
    CHECK(painted->at(0, 0) == defaults);
    CHECK(painted->at(1, 0) == defaults);
  });
  app.run(2, std::move(selected));

  CHECK(observed == 2);
  REQUIRE(app.sink.writes.size() == 3); // Paint, drain diagnostics, shutdown.
  CHECK(app.sink.accepted == std::vector<bool>{true, true, true});
  CAPTURE(app.errors.empty() ? "" : app.errors.front().message);
  CHECK(app.errors.empty());
  CHECK(app.plate.submissions ==
        std::vector<std::pair<Rect, std::uint64_t>>{{producer, 7}});
  CHECK(app.control.submissions ==
        std::vector<std::pair<Rect, std::uint64_t>>{{sibling, 11}});
  CHECK(app.plate.borrows ==
        std::vector<std::pair<Rect, Extent>>{{producer, {16, 16}}});
  CHECK(app.control.borrows ==
        std::vector<std::pair<Rect, Extent>>{{sibling, {8, 16}}});
  CHECK(tfsupport::placements(app.sink.writes[1]).empty());

  const auto& wire = app.sink.writes.front();
  const auto placed = tfsupport::placements(wire);
  CHECK(tfsupport::total_data_transmits(wire) == 2);
  CHECK(wire.find("\033[1;1H\033_Ga=p") != std::string::npos);
  CHECK(wire.find("\033[1;2H\033_Ga=p") != std::string::npos);
  CHECK(wire.find(wide) == std::string::npos);
  tfsupport::TerminalGrid grid(12, 8);
  grid.feed(wire);
  for (int x = 0; x < 2; ++x) {
    CAPTURE(x);
    const auto& cell = grid.at(x, 0);
    CHECK(cell.text == " ");
    CHECK(cell.fg == 0xE0E0F0);
    CHECK(cell.bg == 0x0A0A14);
    CHECK(cell.attrs == Attr::None);
  }

  REQUIRE(placed.size() == 2);
  check_crop(placed.front(), {0, 0, 1, 1});
  check_crop(placed.back(), {1, 0, 1, 1});
  for (const auto& apc : placed) {
    CHECK(key_value(apc, "c") == "1");
    CHECK(key_value(apc, "r") == "1");
    CHECK_FALSE(key_value(apc, "i").empty());
  }
  CHECK(key_value(placed.front(), "i") != key_value(placed.back(), "i"));
}

TEST_CASE("ScrollView keeps a crop refusal for a live tail of a wide grapheme",
          "[scrollview][pixels][scrollview-live-tail-control]") {
  bool saved_lead = false;
  int crop_x = 0;
  SECTION("a live wide lead crosses the right edge") {
  }
  SECTION("a live wide lead crosses the left edge") {
    crop_x = 1;
  }
  SECTION("a saved wide lead crosses the right edge") {
    saved_lead = true;
  }
  SECTION("a saved wide lead crosses the left edge") {
    saved_lead = true;
    crop_x = 1;
  }

  const Rect producer{0, 0, 2, 1};
  const Rect viewport{crop_x, 0, 1, 1};
  const Rect sibling{0, 0, 1, 1};
  const std::string_view wide{"界\u0301"};
  const std::string_view continuation{"\0", 1};
  const Cell defaults;
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(2, 1, Pixel{100, 60, 30, 255});
  app.control.art = tfsupport::solid(1, 1, Pixel{60, 90, 140, 255});
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  app.outer.set_geometry(viewport);
  app.control.set_geometry(sibling);

  const Screen* painted = nullptr;
  Cell final_tail;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) return;
    painted = &screen;
    app.outer.draw(screen);
    if (saved_lead) app.control.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(app.plate.rect() == producer);
    REQUIRE(screen.write_text(0, 0, wide, {210, 90, 40}, {20, 30, 50},
                              Attr::Underline) == 2);
    REQUIRE(painted->text_at(0, 0) == wide);
    REQUIRE(painted->text_at(1, 0) == continuation);
    const Cell lead = painted->at(0, 0);
    const Cell tail = painted->at(1, 0);
    if (saved_lead) app.collect(app.control);
    REQUIRE(painted->at(0, 0) == (saved_lead ? defaults : lead));
    REQUIRE(painted->at(1, 0) == tail);
    app.collect(app.outer);
    CHECK(painted->at(0, 0) == (saved_lead ? defaults : lead));
    CHECK(painted->at(1, 0) == tail);
    // Once the boundary check has observed the snapshot, finish the
    // uncovered tail's repaint before presenting the saved-lead frame.
    if (saved_lead) screen.write_text(1, 0, "R", {210, 90, 40}, {20, 30, 50});
    final_tail = painted->at(1, 0);
  };
  app.set_frame_observer([&](const FrameObservation& observation) {
    CHECK(observation.output_accepted);
    if (app.frame != 1) return;
    CHECK(painted->text_at(0, 0) == (saved_lead ? "" : wide));
    CHECK(painted->text_at(1, 0) == (saved_lead ? "R" : continuation));
    CHECK(painted->at(1, 0) == final_tail);
  });
  app.run(2);

  CHECK(app.plate.submissions.empty());
  using Submission = std::pair<Rect, std::uint64_t>;
  CHECK(app.control.submissions == (saved_lead
                                        ? std::vector<Submission>{{sibling, 7}}
                                        : std::vector<Submission>{}));
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().source == "app");
  CHECK(app.errors.front().message ==
        "ScrollView pixel region: crop boundary splits a wide cell glyph");

  // Kitty only emits shutdown cleanup when the sibling used graphics.
  REQUIRE(app.sink.writes.size() == (saved_lead ? 3u : 2u));
  const auto& wire = app.sink.writes.front();
  CHECK(tfsupport::placements(wire).size() == (saved_lead ? 1u : 0u));
  CHECK((wire.find(wide) != std::string::npos) == !saved_lead);
  if (saved_lead) {
    tfsupport::TerminalGrid grid(12, 8);
    grid.feed(wire);
    CHECK(grid.at(0, 0).text == " ");
    CHECK(grid.at(1, 0).text == "R");
  }
}

#include "termforge/drivers/ansi_rgb_driver.hpp"

namespace {

struct AnsiScrollSlot final : Widget {
  PixelLeaf leaf;
  Rect region{};

  auto draw(Screen& screen) -> void override {
    leaf.set_geometry(region);
    leaf.draw(screen);
  }

  auto pixel_children() -> std::vector<Widget*> override { return {&leaf}; }
};

} // namespace

TEST_CASE(
    "ScrollView keeps a clean ANSI raster through a viewport counter-move",
    "[scrollview][pixels][ansi-counter-move]") {
  struct Step {
    Rect viewport;
    Rect region;
    int raster_cells;
    bool borrow;
    bool accept{true};
    bool acknowledge{false};
  };
  constexpr Rect initial{2, 1, 2, 1};
  constexpr Rect counter_moved{3, 1, 2, 1};
  constexpr Rect moved{4, 1, 2, 1};
  constexpr Rect first_region{1, 0, 1, 1};
  constexpr Rect second_region{0, 0, 1, 1};
  constexpr Rect wider_region{0, 0, 2, 1};
  const std::array steps{
      Step{initial, first_region, 1, true, true, true},
      Step{counter_moved, second_region, 0, false},
      Step{counter_moved, second_region, 0, false},
      Step{counter_moved, second_region, 0, false},
      Step{moved, second_region, 1, true}, // Destination changes.
      Step{moved, second_region, 0, false,
           false}, // Unrelated cell write refused.
      Step{moved, second_region, 1,
           true},                         // Renderer repaints the clean raster.
      Step{moved, wider_region, 2, true}, // Producer and destination widen.
      Step{moved, wider_region, 2, true, false}, // Dirty revision is refused.
      Step{moved, wider_region, 2, true, true, true},
      Step{moved, wider_region, 0, false},
  };

  AnsiScrollSlot slot;
  auto& leaf = slot.leaf;
  leaf.art = tfsupport::solid(1, 2, Pixel{12, 34, 56, 255});
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, {0, 0, 2, 1}}}));
  auto ansi = std::make_unique<AnsiRgbDriver>();
  REQUIRE(ansi->capabilities().truecolor);
  REQUIRE_FALSE(ansi->capabilities().kitty_graphics);
  REQUIRE(ansi->max_pinned_images() == 0);
  REQUIRE(ansi->supports_image_placement(leaf.placement));
  CHECK_FALSE(
      ansi->supports_image_placement({.source = PixelRect{0, 0, 1, 1}}));

  app.paint = [&](Screen& screen, int i) {
    const auto& step = steps.at(i);
    CAPTURE(i);
    if (i == 8) {
      leaf.art = tfsupport::solid(1, 2, Pixel{57, 35, 13, 255});
      leaf.state.content_revision = 8;
      leaf.state.content_dirty = true;
    }
    CHECK(leaf.state.content_dirty == (i == 0 || i == 8 || i == 9));
    CHECK(leaf.state.content_revision == (i < 8 ? 7u : 8u));
    app.sink.refuse = !step.accept;
    if (i >= 5) screen.write_text(0, 0, "R", Rgb{200, 200, 200}, Rgb{});
    app.outer.set_geometry(step.viewport);
    slot.region = step.region;
    app.outer.draw(screen);
    CHECK(app.outer.viewport_rect() == step.viewport);
    CHECK(slot.rect() == Rect{0, 0, 2, 1});
    CHECK(slot.rect().intersect(leaf.rect()) == step.region);

    const int x = step.viewport.x + step.region.x;
    const int y = step.viewport.y + step.region.y;
    CHECK(screen.text_at(x, y) == "Q");
    app.collect(app.outer);
    CHECK(std::as_const(screen).at(x, y) == Cell{});
  };

  constexpr std::string_view half_block = "\xE2\x96\x80";
  tfsupport::TerminalGrid grid(12, 8);
  std::size_t frame = 0;
  std::size_t prior_encoded = 0, prior_raster = 0, prior_acknowledged = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const auto& step = steps.at(frame);
    CAPTURE(frame, step.viewport.x, step.region.x, step.region.w);
    REQUIRE(app.sink.writes.size() == frame + 1);
    const auto& wire = app.sink.writes.back();
    CHECK(observed.output_accepted == step.accept);
    CHECK(app.sink.accepted.back() == observed.output_accepted);
    CHECK(observed.bytes.cells == wire.size());
    CHECK(observed.bytes.image_transmit == 0);
    CHECK(observed.bytes.image_edit == 0);

    int raster_cells = 0;
    for (auto at = wire.find(half_block); at != std::string::npos;
         at = wire.find(half_block, at + half_block.size()))
      ++raster_cells;
    CHECK(raster_cells == step.raster_cells);

    REQUIRE(leaf.enumerations == static_cast<int>(frame + 1));
    REQUIRE(leaf.state_rects.size() == frame + 1);
    REQUIRE(leaf.placement_rects.size() == frame + 1);
    CHECK(leaf.state_rects.back() == step.region);
    CHECK(leaf.placement_rects.back() == step.region);
    const std::size_t encoded_calls =
        leaf.encoded_borrows.size() - prior_encoded;
    const std::size_t raster_calls = leaf.borrows.size() - prior_raster;
    CHECK(encoded_calls == static_cast<std::size_t>(step.borrow));
    CHECK(raster_calls == static_cast<std::size_t>(step.borrow));
    if (encoded_calls != 0) CHECK(leaf.encoded_borrows.back() == step.region);
    if (raster_calls != 0) {
      CHECK(leaf.borrows.back().first == step.region);
      CHECK(leaf.borrows.back().second == Extent{step.region.w, 2});
    }
    CHECK(leaf.submissions.size() - prior_acknowledged ==
          static_cast<std::size_t>(step.acknowledge));
    if (step.acknowledge) {
      REQUIRE_FALSE(leaf.submissions.empty());
      CHECK(leaf.submissions.back().first == step.region);
      CHECK(leaf.submissions.back().second == (frame == 0 ? 7u : 8u));
    }
    if (observed.output_accepted) grid.feed(wire);
    const int x = step.viewport.x + step.region.x;
    const int y = step.viewport.y + step.region.y;
    const int rgb = frame < 9 ? 0x0c2238 : 0x39230d;
    for (int column = x; column < x + step.region.w; ++column) {
      CHECK(grid.at(column, y).text == half_block);
      CHECK(grid.at(column, y).fg == rgb);
      CHECK(grid.at(column, y).bg == rgb);
    }

    prior_encoded = leaf.encoded_borrows.size();
    prior_raster = leaf.borrows.size();
    prior_acknowledged = leaf.submissions.size();
    ++frame;
  });
  app.run(static_cast<int>(steps.size()), std::move(ansi));
  CHECK(frame == steps.size());
  CHECK(app.sink.writes.size() == steps.size());
  REQUIRE(app.errors.size() == 2);
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    CHECK(error.message == "refused");
  }
}

TEST_CASE("ScrollView repaints an ANSI raster after partial visibility",
          "[scrollview][pixels][ansi-partial-recovery]") {
  bool change_content = false;
  SECTION("the accepted revision stays clean") {
  }
  SECTION("a new revision dirties while the crop is refused") {
    change_content = true;
  }

  constexpr Rect full{2, 1, 2, 1};
  constexpr Rect clipped{2, 1, 1, 1};
  constexpr Rect producer{0, 0, 2, 1};
  constexpr std::array viewports{full, full, clipped, clipped, full, full};
  constexpr std::array raster_cells{2, 0, 0, 0, 2, 0};
  constexpr std::string_view half_block = "\xE2\x96\x80";
  constexpr int initial_left = 0x0c2238;
  constexpr int initial_right = 0x4e5a66;
  constexpr int updated_left = 0x39230d;
  constexpr int updated_right = 0x69533d;

  AnsiScrollSlot slot;
  slot.region = producer;
  auto& leaf = slot.leaf;
  leaf.art = tfsupport::solid(2, 2, Pixel{12, 34, 56, 255});
  leaf.art.at(1, 0) = leaf.art.at(1, 1) = Pixel{78, 90, 102, 255};

  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, producer}}));
  auto ansi = std::make_unique<AnsiRgbDriver>();
  REQUIRE(ansi->capabilities().truecolor);
  REQUIRE_FALSE(ansi->capabilities().kitty_graphics);
  REQUIRE(ansi->max_pinned_images() == 0);
  REQUIRE(ansi->supports_image_placement(leaf.placement));
  REQUIRE_FALSE(
      ansi->supports_image_placement({.source = PixelRect{0, 0, 1, 1}}));

  app.paint = [&](Screen& screen, int i) {
    const Rect viewport = viewports.at(i);
    CAPTURE(i, change_content, viewport.w);
    if (change_content && i == 3) {
      leaf.art = tfsupport::solid(2, 2, Pixel{57, 35, 13, 255});
      leaf.art.at(1, 0) = leaf.art.at(1, 1) = Pixel{105, 83, 61, 255};
      leaf.state.content_revision = 8;
      leaf.state.content_dirty = true;
    }
    CHECK(leaf.state.content_dirty ==
          (i == 0 || (change_content && i >= 3 && i <= 4)));
    CHECK(leaf.state.content_revision == (change_content && i >= 3 ? 8u : 7u));
    app.outer.set_geometry(viewport);
    app.outer.draw(screen);
    CHECK(app.outer.viewport_rect() == viewport);
    CHECK(slot.rect() == producer);
    CHECK(leaf.rect() == producer);
    REQUIRE(screen.text_at(full.x, full.y) == "Q");
    const Cell authored = std::as_const(screen).at(full.x, full.y);
    app.collect(app.outer);
    if (viewport == clipped) {
      CHECK(std::as_const(screen).at(full.x, full.y) == authored);
      CHECK(screen.text_at(full.x, full.y) == "Q");
    }
  };

  tfsupport::TerminalGrid grid(12, 8);
  using Submission = std::pair<Rect, std::uint64_t>;
  std::size_t frame = 0;
  std::size_t prior_encoded = 0;
  std::size_t prior_raster = 0;
  std::size_t prior_submissions = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const Rect viewport = viewports.at(frame);
    const bool partial = viewport == clipped;
    CAPTURE(frame, change_content, viewport.w);
    REQUIRE(app.sink.writes.size() == frame + 1);
    REQUIRE(app.sink.accepted.size() == frame + 1);
    REQUIRE(observed.output_accepted);
    REQUIRE(app.sink.accepted.back());
    const auto& wire = app.sink.writes.back();
    CHECK(observed.bytes.cells == wire.size());
    CHECK(observed.bytes.image_transmit == 0);
    CHECK(observed.bytes.image_edit == 0);
    grid.feed(wire);
    int half_blocks = 0;
    for (auto at = wire.find(half_block); at != std::string::npos;
         at = wire.find(half_block, at + half_block.size()))
      ++half_blocks;

    REQUIRE(leaf.enumerations == static_cast<int>(frame + 1));
    REQUIRE(leaf.state_rects.size() == frame + 1);
    REQUIRE(leaf.placement_rects.size() == frame + 1);
    CHECK(leaf.state_rects.back() == producer);
    CHECK(leaf.placement_rects.back() == producer);

    const auto encoded_calls = leaf.encoded_borrows.size() - prior_encoded;
    const auto raster_calls = leaf.borrows.size() - prior_raster;
    const auto acknowledgements = leaf.submissions.size() - prior_submissions;
    const auto& left = grid.at(full.x, full.y);
    const auto& right = grid.at(full.x + 1, full.y);
    CAPTURE(wire.size(), half_blocks, encoded_calls, raster_calls,
            acknowledgements, leaf.state.content_revision,
            leaf.state.content_dirty, app.errors.size(), left.text, left.fg,
            left.bg, right.text, right.fg, right.bg);
    CHECK(app.errors.size() == (frame >= 3 ? 1u : 0u));
    CHECK(half_blocks == raster_cells.at(frame));
    const auto expected_calls = raster_cells.at(frame) ? 1u : 0u;
    CHECK(encoded_calls == expected_calls);
    CHECK(raster_calls == expected_calls);
    if (encoded_calls != 0) CHECK(leaf.encoded_borrows.back() == producer);
    if (raster_calls != 0)
      CHECK(leaf.borrows.back() == std::pair{producer, Extent{2, 2}});
    const bool expect_ack = frame == 0 || (change_content && frame == 4);
    CHECK(acknowledgements == static_cast<std::size_t>(expect_ack));
    const std::uint64_t revision = frame == 0 || !change_content ? 7u : 8u;
    for (std::size_t i = prior_submissions; i < leaf.submissions.size(); ++i)
      CHECK(leaf.submissions[i] == Submission{producer, revision});

    if (partial) {
      CHECK(left.text == "Q");
      CHECK(left.fg == 0xc8c8c8);
      CHECK(left.bg == 0x000000);
    } else {
      const bool updated = change_content && frame >= 4;
      CHECK(left.text == half_block);
      CHECK(left.fg == (updated ? updated_left : initial_left));
      CHECK(left.bg == left.fg);
      CHECK(right.text == half_block);
      CHECK(right.fg == (updated ? updated_right : initial_right));
      CHECK(right.bg == right.fg);
    }

    prior_encoded = leaf.encoded_borrows.size();
    prior_raster = leaf.borrows.size();
    prior_submissions = leaf.submissions.size();
    ++frame;
  });
  app.run(static_cast<int>(viewports.size()), std::move(ansi));

  CHECK(frame == viewports.size());
  CHECK(app.sink.writes.size() == viewports.size());
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().source == "app");
  CHECK(app.errors.front().message ==
        "ScrollView pixel region: driver cannot honour the image placement");
}

namespace {

// TerminalGrid skips unrecognized controls. Reject them here before using it
// as evidence of the physical cells left by an accepted ANSI frame.
auto require_ansi_vacated_cell_wire(std::string_view wire) -> void {
  constexpr std::string_view half_block = "\xE2\x96\x80";
  while (!wire.empty()) {
    if (wire.starts_with(half_block)) {
      wire.remove_prefix(half_block.size());
    } else if (wire.starts_with("\033[")) {
      const auto final = wire.find_first_not_of("0123456789;", 2);
      REQUIRE(final != std::string_view::npos);
      const auto parameters = wire.substr(2, final - 2);
      const auto separators = std::ranges::count(parameters, ';');
      CAPTURE(wire[final], parameters);
      if (wire[final] == 'H') {
        REQUIRE(separators == 1);
      } else {
        REQUIRE(wire[final] == 'm');
        const bool rgb =
            parameters.starts_with("38;2;") || parameters.starts_with("48;2;");
        REQUIRE(((rgb && separators == 4) || parameters == "0" ||
                 parameters == "3" || parameters == "4"));
      }
      wire.remove_prefix(final + 1);
    } else {
      const auto byte = static_cast<unsigned char>(wire.front());
      REQUIRE((byte >= 0x20 && byte <= 0x7e));
      wire.remove_prefix(1);
    }
  }
}

} // namespace

TEST_CASE(
    "ScrollView restores the physical cell outside a narrowed ANSI viewport",
    "[scrollview][pixels][ansi-vacated-cell]") {
  bool authored_neighbor = false;
  SECTION("the vacated cell is the default Screen cell") {
  }
  SECTION("the vacated cell carries independently authored content") {
    authored_neighbor = true;
  }

  constexpr Rect producer{0, 0, 2, 1};
  constexpr Rect full{2, 1, 2, 1};
  constexpr Rect narrow{2, 1, 1, 1};
  constexpr int row = 1;
  constexpr int left_x = 2;
  constexpr int right_x = 3;
  constexpr std::array viewports{full, full, narrow, narrow, full, full};
  constexpr std::string_view half_block = "\xE2\x96\x80";
  constexpr Rgb neighbor_fg{13, 87, 142};
  constexpr Rgb neighbor_bg{41, 22, 99};
  constexpr Attr neighbor_attrs = Attr::Italic | Attr::Underline;
  const auto rgb = [](Rgb color) {
    return (color.r << 16) | (color.g << 8) | color.b;
  };

  AnsiScrollSlot slot;
  slot.region = producer;
  auto& leaf = slot.leaf;
  leaf.art = tfsupport::solid(2, 2, Pixel{12, 34, 56, 255});
  leaf.art.at(1, 0) = leaf.art.at(1, 1) = Pixel{78, 90, 102, 255};

  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, producer}}));
  auto ansi = std::make_unique<AnsiRgbDriver>();
  REQUIRE(ansi->capabilities().truecolor);
  REQUIRE_FALSE(ansi->capabilities().kitty_graphics);
  REQUIRE(ansi->max_pinned_images() == 0);
  REQUIRE(leaf.placement.fit == PlacementFit::Stretch);
  REQUIRE(ansi->supports_image_placement(leaf.placement));
  REQUIRE_FALSE(
      ansi->supports_image_placement({.source = PixelRect{0, 0, 1, 1}}));

  Cell right_cell;
  std::string right_text;
  app.paint = [&](Screen& screen, int i) {
    const Rect viewport = viewports.at(i);
    const bool partial = viewport == narrow;
    CAPTURE(i, authored_neighbor);
    CHECK(leaf.state.content_revision == 7);
    CHECK(leaf.state.content_dirty == (i == 0));
    REQUIRE(std::as_const(screen).at(right_x, row) == Cell{});
    REQUIRE(screen.text_at(right_x, row).empty());
    app.outer.set_geometry(viewport);
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    CHECK(slot.rect() == producer);
    CHECK(leaf.rect() == producer);
    if (partial && authored_neighbor)
      screen.write_text(right_x, row, "N", neighbor_fg, neighbor_bg,
                        neighbor_attrs);
    right_cell = std::as_const(screen).at(right_x, row);
    right_text = screen.text_at(right_x, row);
    REQUIRE(screen.text_at(left_x, row) == "Q");
    const auto left_cell = std::as_const(screen).at(left_x, row);
    app.collect(app.outer);
    if (partial) {
      CHECK(std::as_const(screen).at(right_x, row) == right_cell);
      CHECK(screen.text_at(right_x, row) == right_text);
      CHECK(std::as_const(screen).at(left_x, row) == left_cell);
      CHECK(screen.text_at(left_x, row) == "Q");
    }
  };

  tfsupport::TerminalGrid grid(12, 8);
  std::size_t frame = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const bool partial = viewports.at(frame) == narrow;
    CAPTURE(frame, authored_neighbor);
    REQUIRE(app.sink.writes.size() == frame + 1);
    REQUIRE(app.sink.accepted.size() == frame + 1);
    REQUIRE(observed.output_accepted);
    REQUIRE(app.sink.accepted.back());
    const std::string_view wire = app.sink.writes.back();
    {
      constexpr std::string_view digits = "0123456789abcdef";
      std::string hex;
      for (const unsigned char byte : wire) {
        hex += digits[byte >> 4];
        hex += digits[byte & 0x0f];
      }
      INFO("accepted hex " << (authored_neighbor ? "neighbor" : "default")
                           << ' ' << frame << ' ' << (hex.empty() ? "-" : hex));
      CHECK(observed.bytes.cells == wire.size());
    }
    CHECK(observed.bytes.image_transmit == 0);
    CHECK(observed.bytes.image_edit == 0);
    require_ansi_vacated_cell_wire(wire);
    grid.feed(wire);
    if (frame == 1 || frame == 3 || frame == 5) CHECK(wire.empty());

    CHECK(app.errors.size() == (frame >= 3 ? 1u : 0u));
    CHECK(leaf.enumerations == static_cast<int>(frame + 1));
    CHECK(leaf.state_rects == std::vector<Rect>(frame + 1, producer));
    CHECK(leaf.placement_rects == std::vector<Rect>(frame + 1, producer));
    const std::size_t borrows = frame >= 4 ? 2 : 1;
    using RasterBorrow = std::pair<Rect, Extent>;
    CHECK(leaf.encoded_borrows == std::vector<Rect>(borrows, producer));
    CHECK(leaf.borrows ==
          std::vector<RasterBorrow>(borrows, {producer, Extent{2, 2}}));
    using Submission = std::pair<Rect, std::uint64_t>;
    CHECK(leaf.submissions == std::vector<Submission>{{producer, 7}});
    CHECK(leaf.state.content_revision == 7);
    CHECK_FALSE(leaf.state.content_dirty);

    const auto& left_wire = grid.at(left_x, row);
    const auto& right_wire = grid.at(right_x, row);
    if (partial) {
      CHECK(left_wire.text == "Q");
      CHECK(left_wire.fg == 0xc8c8c8);
      CHECK(left_wire.bg == 0);
      CHECK(left_wire.attrs == Attr::None);
      if (authored_neighbor) {
        CHECK(right_text == "N");
        CHECK(right_cell.fg == neighbor_fg);
        CHECK(right_cell.bg == neighbor_bg);
        CHECK(right_cell.attrs == neighbor_attrs);
      } else {
        CHECK(right_text.empty());
        CHECK(right_cell == Cell{});
      }
      CHECK(right_wire.text == (right_text.empty() ? " " : right_text));
      CHECK(right_wire.fg == rgb(right_cell.fg));
      CHECK(right_wire.bg == rgb(right_cell.bg));
      CHECK(right_wire.attrs == right_cell.attrs);
    } else {
      CHECK(left_wire.text == half_block);
      CHECK(left_wire.fg == 0x0c2238);
      CHECK(left_wire.bg == 0x0c2238);
      CHECK(left_wire.attrs == Attr::None);
      CHECK(right_wire.text == half_block);
      CHECK(right_wire.fg == 0x4e5a66);
      CHECK(right_wire.bg == 0x4e5a66);
      CHECK(right_wire.attrs == Attr::None);
    }
    ++frame;
  });
  app.run(static_cast<int>(viewports.size()), std::move(ansi));

  CHECK(frame == viewports.size());
  CHECK(app.sink.writes.size() == viewports.size());
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().source == "app");
  CHECK(app.errors.front().message ==
        "ScrollView pixel region: driver cannot honour the image placement");
}

TEST_CASE("ScrollView narrowing preserves a clean overlapping ANSI raster",
          "[scrollview][pixels][ansi-vacated-overlap]") {
  constexpr Rect producer{0, 0, 2, 1};
  constexpr Rect full{2, 1, 2, 1};
  constexpr Rect narrow{2, 1, 1, 1};
  constexpr Rect overlap{3, 1, 1, 1};
  constexpr std::array viewports{full, full, narrow, narrow};
  constexpr std::string_view half_block = "\xE2\x96\x80";
  constexpr Pixel upper{29, 137, 211, 255};
  constexpr Pixel lower{207, 53, 91, 255};
  constexpr int overlap_fg = 0x1d89d3;
  constexpr int overlap_bg = 0xcf355b;

  AnsiScrollSlot slot;
  slot.region = producer;
  auto& leaf = slot.leaf;
  leaf.art = tfsupport::solid(2, 2, Pixel{12, 34, 56, 255});
  leaf.art.at(1, 0) = leaf.art.at(1, 1) = Pixel{78, 90, 102, 255};

  ScrollPixelApp app;
  auto& control = app.control;
  control.set_geometry(overlap);
  control.art = tfsupport::solid(1, 2, upper);
  control.art.at(0, 1) = lower;
  control.state.content_revision = 19;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, producer}}));
  auto ansi = std::make_unique<AnsiRgbDriver>();
  REQUIRE(ansi->capabilities().truecolor);
  REQUIRE_FALSE(ansi->capabilities().kitty_graphics);
  REQUIRE(ansi->max_pinned_images() == 0);
  REQUIRE(ansi->supports_image_placement(leaf.placement));
  REQUIRE(ansi->supports_image_placement(control.placement));
  REQUIRE_FALSE(
      ansi->supports_image_placement({.source = PixelRect{0, 0, 1, 1}}));

  app.paint = [&](Screen& screen, int i) {
    const Rect viewport = viewports.at(i);
    CAPTURE(i);
    CHECK(leaf.state.content_dirty == (i == 0));
    CHECK(control.state.content_dirty == (i == 0));
    app.outer.set_geometry(viewport);
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    CHECK(slot.rect() == producer);
    CHECK(leaf.rect() == producer);
    REQUIRE(screen.text_at(full.x, full.y) == "Q");
    const Cell authored_left = std::as_const(screen).at(full.x, full.y);
    app.collect(app.outer);
    if (viewport == narrow) {
      CHECK(std::as_const(screen).at(full.x, full.y) == authored_left);
      CHECK(screen.text_at(full.x, full.y) == "Q");
      CHECK(std::as_const(screen).at(overlap.x, overlap.y) == Cell{});
    }
    control.draw(screen);
    REQUIRE(screen.text_at(overlap.x, overlap.y) == "Q");
    app.collect(control);
    CHECK(std::as_const(screen).at(overlap.x, overlap.y) == Cell{});
  };

  tfsupport::TerminalGrid grid(12, 8);
  std::size_t frame = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    CAPTURE(frame);
    const bool partial = viewports.at(frame) == narrow;
    REQUIRE(app.sink.writes.size() == frame + 1);
    REQUIRE(app.sink.accepted.size() == frame + 1);
    REQUIRE(observed.output_accepted);
    REQUIRE(app.sink.accepted.back());
    const std::string_view wire = app.sink.writes.back();
    {
      constexpr std::string_view digits = "0123456789abcdef";
      std::string hex;
      for (const unsigned char byte : wire) {
        hex += digits[byte >> 4];
        hex += digits[byte & 0x0f];
      }
      INFO("accepted overlap hex " << frame << ' '
                                   << (hex.empty() ? "-" : hex));
      CHECK(observed.bytes.cells == wire.size());
    }
    CHECK(observed.bytes.image_transmit == 0);
    CHECK(observed.bytes.image_edit == 0);
    require_ansi_vacated_cell_wire(wire);
    grid.feed(wire);

    constexpr std::string_view control_paint =
        "\033[38;2;29;137;211m\033[48;2;207;53;91m\xE2\x96\x80";
    const auto control_at = wire.find(control_paint);
    if (frame == 0) {
      constexpr std::string_view viewport_right_paint =
          "\033[38;2;78;90;102m\033[48;2;78;90;102m\xE2\x96\x80";
      const auto viewport_right_at = wire.find(viewport_right_paint);
      REQUIRE(viewport_right_at != std::string_view::npos);
      REQUIRE(control_at != std::string_view::npos);
      CHECK(viewport_right_at < control_at);
      CHECK(wire.find(control_paint, control_at + 1) == std::string_view::npos);
    } else {
      CHECK(control_at == std::string_view::npos);
      CHECK(wire.find(half_block) == std::string_view::npos);
    }
    if (frame == 1 || frame == 3) CHECK(wire.empty());
    CHECK(app.errors.size() == (frame == 3 ? 1u : 0u));

    using RasterBorrow = std::pair<Rect, Extent>;
    using Submission = std::pair<Rect, std::uint64_t>;
    const auto check_producer = [&](const PixelLeaf& pixel, Rect rect,
                                    Extent extent, std::uint64_t revision) {
      CHECK(pixel.enumerations == static_cast<int>(frame + 1));
      CHECK(pixel.state_rects == std::vector<Rect>(frame + 1, rect));
      CHECK(pixel.placement_rects == std::vector<Rect>(frame + 1, rect));
      CHECK(pixel.encoded_borrows == std::vector<Rect>{rect});
      CHECK(pixel.borrows == std::vector<RasterBorrow>{{rect, extent}});
      CHECK(pixel.submissions == std::vector<Submission>{{rect, revision}});
      CHECK(pixel.state.content_revision == revision);
      CHECK_FALSE(pixel.state.content_dirty);
    };
    check_producer(leaf, producer, {2, 2}, 7);
    check_producer(control, overlap, {1, 2}, 19);

    const auto& left = grid.at(full.x, full.y);
    CHECK(left.text == (partial ? "Q" : half_block));
    CHECK(left.fg == (partial ? 0xc8c8c8 : 0x0c2238));
    CHECK(left.bg == (partial ? 0 : 0x0c2238));
    CHECK(left.attrs == Attr::None);
    const auto& top = grid.at(overlap.x, overlap.y);
    CHECK(top.text == half_block);
    CHECK(top.fg == overlap_fg);
    CHECK(top.bg == overlap_bg);
    CHECK(top.attrs == Attr::None);
    ++frame;
  });
  app.run(static_cast<int>(viewports.size()), std::move(ansi));

  CHECK(frame == viewports.size());
  CHECK(app.sink.writes.size() == viewports.size());
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().source == "app");
  CHECK(app.errors.front().message ==
        "ScrollView pixel region: driver cannot honour the image placement");
}

TEST_CASE("ScrollView refusal restores only the latest fallback at each "
          "physical cell",
          "[scrollview][pixels][scrollview-repaint-controls]") {
  enum class Repaint { None, Disjoint, OtherScreen, Overlap, DuringDraw };
  auto repaint = Repaint::None;
  SECTION("mutable reads and repeated collection with no repaint") {
  }
  SECTION("repeated physical draws outside the saved cells") {
    repaint = Repaint::Disjoint;
  }
  SECTION("overlapping draws on copies of the physical screen") {
    repaint = Repaint::OtherScreen;
  }
  SECTION("only the intersecting cells lose their earlier fallback") {
    repaint = Repaint::Overlap;
  }

  SECTION("a slot composite follows a collection during the draw") {
    repaint = Repaint::DuringDraw;
  }

  struct RepaintLeaf final : Widget {
    std::function<void()> before_paint;

    auto draw(Screen& scratch) -> void override {
      if (before_paint) before_paint();
      scratch.write_text(0, 0, "QQ", Rgb{}, Rgb{});
    }
  } probe;

  constexpr Rect region{0, 0, 4, 2};
  constexpr Rect local_repaint{0, 0, 2, 1};
  constexpr Rgb old_fg{210, 90, 40}, old_bg{20, 30, 50};
  constexpr Rgb new_fg{15, 111, 207}, new_bg{33, 49, 65};
  const auto packed = [](Rgb color) {
    return (static_cast<int>(color.r) << 16) |
           (static_cast<int>(color.g) << 8) | static_cast<int>(color.b);
  };
  const Cell defaults;
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(4, 2, Pixel{100, 60, 30, 255});
  app.control.art = tfsupport::solid(4, 2, Pixel{60, 90, 140, 255});
  app.control.set_geometry(region);
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&app.plate, region}}));
  app.outer.set_geometry(region);
  const bool collect_during_draw = repaint == Repaint::DuringDraw;
  Widget& repaint_leaf =
      collect_during_draw ? static_cast<Widget&>(probe) : app.hidden;
  REQUIRE(app.nested.set_items(
      std::array{ScrollViewItem{&repaint_leaf, local_repaint}}));
  app.nested.set_geometry({repaint == Repaint::Disjoint ? 5 : 1, 0, 2, 1});

  auto selected = std::make_unique<KittyDriver>();
  const auto capacity = selected->max_pinned_images();
  REQUIRE(capacity > 1);
  const Screen* painted = nullptr;
  std::array<Cell, 8> expected_cells;
  std::array<std::string_view, 8> expected_text;
  const auto expect_cell = [&](const Screen& screen, int x, int y,
                               std::string_view text) {
    const auto index = static_cast<std::size_t>(y * region.w + x);
    expected_cells[index] = screen.at(x, y);
    expected_text[index] = text;
  };
  const auto check_blank = [&](const Screen& screen) {
    for (int y = 0; y < region.h; ++y)
      for (int x = 0; x < region.w; ++x) {
        CAPTURE(x, y);
        CHECK(screen.at(x, y) == defaults);
        CHECK(screen.text_at(x, y).empty());
      }
  };
  app.paint = [&](Screen& screen, int frame) {
    if (frame == 2) return; // Let both frames' refusals reach on_event.
    if (frame == 0) app.reserve_pins();
    painted = &screen;
    app.outer.draw(screen);
    CHECK(app.outer.viewport_rect() == region);
    const auto glyph = frame == 0 ? "R" : "T";
    for (int y = 0; y < region.h; ++y)
      for (int x = 0; x < region.w; ++x) {
        REQUIRE(screen.write_text(x, y, glyph, old_fg, old_bg, Attr::Bold) ==
                1);
        expect_cell(screen, x, y, glyph);
      }
    Cell& middle = screen.at(1, 0);
    app.collect(app.control);
    check_blank(screen);
    CHECK(screen.at(1, 0) == defaults); // The mutable accessor can just read.
    CHECK(middle == defaults);
    if (frame == 0) {
      if (repaint == Repaint::OtherScreen) {
        Screen copy = screen;
        app.nested.draw(copy);
        REQUIRE(copy.text_at(1, 0) == "Q");
        Screen moved = std::move(copy);
        app.nested.draw(moved);
        REQUIRE(moved.text_at(2, 0) == "Q");
        check_blank(screen);
      } else if (repaint != Repaint::None) {
        const int x = app.nested.rect().x;
        app.nested.draw(screen);
        REQUIRE(screen.text_at(x, 0) == "Q");
        if (collect_during_draw) {
          probe.before_paint = [&] {
            REQUIRE(screen.text_at(1, 0).empty()); // The background fill ran.
            REQUIRE(screen.write_text(1, 0, "V", old_fg, old_bg, Attr::Bold) ==
                    1);
            app.collect(app.control);
            REQUIRE(middle == defaults);
          };
        }
        app.nested.draw(screen);
        probe.before_paint = {};
        REQUIRE(screen.text_at(x + 1, 0) == "Q");
        if (repaint == Repaint::Overlap || collect_during_draw) {
          middle = Cell{};
          expect_cell(screen, 1, 0, "");
          REQUIRE(screen.write_text(2, 0, "N", new_fg, new_bg,
                                    Attr::Underline) == 1);
          expect_cell(screen, 2, 0, "N");
        }
      }
    }
    app.collect(app.control);
    check_blank(screen);
    app.collect(app.outer);
    check_blank(screen);
  };

  tfsupport::TerminalGrid grid(12, 8);
  int observed = 0;
  app.set_frame_observer([&](const FrameObservation& observation) {
    const int frame = observed++;
    CAPTURE(frame);
    REQUIRE(observation.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    const auto& wire = app.sink.writes.back();
    CHECK(tfsupport::total_data_transmits(wire) ==
          (frame == 0 ? static_cast<int>(capacity) : 0));
    CHECK(tfsupport::placements(wire).empty());
    CHECK(app.plate.submissions.empty());
    CHECK(app.control.submissions.empty());
    if (frame == 2) return;
    grid.feed(wire);
    for (int y = 0; y < region.h; ++y)
      for (int x = 0; x < region.w; ++x) {
        CAPTURE(x, y);
        const auto index = static_cast<std::size_t>(y * region.w + x);
        const auto& expected = expected_cells[index];
        const auto text = expected_text[index];
        CHECK(painted->at(x, y) == expected);
        CHECK(painted->text_at(x, y) == text);
        const auto& cell = grid.at(x, y);
        CHECK(cell.text == (text.empty() ? " " : text));
        CHECK(cell.fg == packed(expected.fg));
        CHECK(cell.bg == packed(expected.bg));
        CHECK(cell.attrs == expected.attrs);
      }
  });
  app.run(3, std::move(selected));

  CHECK(observed == 3);
  CHECK(app.sink.accepted == std::vector<bool>{true, true, true, true});
  CHECK(app.plate.borrows.size() == 2);
  CHECK(app.control.borrows.size() == (collect_during_draw ? 5u : 4u));
  CHECK(app.hidden.borrows.empty());
  REQUIRE(app.errors.size() == (collect_during_draw ? 6u : 5u));
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    CHECK(error.source == "kitty");
    CHECK(error.message.starts_with("pin_image:"));
    CHECK(error.message.find("application-resident ids are unavailable") !=
          std::string::npos);
  }
}

TEST_CASE(
    "ScrollView keeps an accepted raster and its clean neighbor after repaint",
    "[scrollview][pixels][scrollview-repaint-controls]") {
  constexpr Rect region{1, 1, 2, 1};
  constexpr Rect producer{0, 0, 2, 1};
  constexpr Rect neighbor{3, 1, 1, 1};
  constexpr std::string_view half_block = "\xE2\x96\x80";
  const Cell defaults;
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(2, 2, Pixel{100, 60, 30, 255});
  app.control.art = tfsupport::solid(1, 2, Pixel{29, 137, 211, 255});
  app.control.art.at(0, 1) = Pixel{207, 53, 91, 255};
  app.control.state.content_revision = 19;
  app.control.set_geometry(neighbor);
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  app.outer.set_geometry(region);

  const Screen* painted = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    CAPTURE(frame);
    painted = &screen;
    app.outer.draw(screen);
    app.control.draw(screen);
    REQUIRE(screen.text_at(2, 1) == "Q");
    REQUIRE(screen.text_at(3, 1) == "Q");
    app.collect(app.outer);
    app.collect(app.control);
    for (int x = 1; x <= 3; ++x)
      CHECK(screen.at(x, 1) == defaults);
    app.outer.draw(screen);
    REQUIRE(screen.text_at(1, 1) == "Q");
    REQUIRE(screen.text_at(2, 1) == "Q");
    REQUIRE(screen.at(3, 1) == defaults);
    screen.at(1, 1) = Cell{};
    screen.at(2, 1) = Cell{};
  };

  tfsupport::TerminalGrid grid(12, 8);
  int observed = 0;
  app.set_frame_observer([&](const FrameObservation& observation) {
    const int frame = observed++;
    CAPTURE(frame);
    REQUIRE(observation.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    const auto& wire = app.sink.writes.back();
    if (frame != 0) CHECK(wire.empty());
    grid.feed(wire);
    for (int x = 1; x <= 3; ++x) {
      CAPTURE(x);
      CHECK(painted->at(x, 1) == defaults);
      CHECK(grid.at(x, 1).text == half_block);
      CHECK(grid.at(x, 1).fg == (x == 3 ? 0x1d89d3 : 0x643c1e));
      CHECK(grid.at(x, 1).bg == (x == 3 ? 0xcf355b : 0x643c1e));
      CHECK(grid.at(x, 1).attrs == Attr::None);
    }
    using Submission = std::pair<Rect, std::uint64_t>;
    CHECK(app.plate.submissions == std::vector<Submission>{{producer, 7}});
    CHECK(app.control.submissions == std::vector<Submission>{{neighbor, 19}});
  });
  app.run(3, std::make_unique<AnsiRgbDriver>());

  CHECK(observed == 3);
  CHECK(app.sink.accepted == std::vector<bool>{true, true, true});
  CHECK(app.plate.borrows.size() == 1);
  CHECK(app.control.borrows.size() == 1);
  CHECK(app.errors.empty());
}

TEST_CASE("ScrollView pin refusal preserves an explicit physical clear or fill",
          "[scrollview][pixels][scrollview-physical-clear]") {
  enum class Repaint {
    Clear,
    IntersectingFill,
    DisjointFill,
    OtherScreen,
    EqualCell
  };
  auto repaint = Repaint::Clear;
  SECTION("clear the physical Screen") {
  }
  SECTION("fill the collected cell") {
    repaint = Repaint::IntersectingFill;
  }
  SECTION("fill a disjoint cell on the same row") {
    repaint = Repaint::DisjointFill;
  }
  SECTION("clear and fill a different Screen") {
    repaint = Repaint::OtherScreen;
  }
  SECTION("assign the same value through a retained Cell reference") {
    repaint = Repaint::EqualCell;
  }

  ScrollPixelApp app;
  constexpr Rect region{1, 0, 1, 1};
  const Cell blank;
  app.plate.art = tfsupport::solid(1, 1, Pixel{100, 60, 30, 255});
  REQUIRE(app.outer.set_items(
      std::array{ScrollViewItem{&app.plate, {0, 0, 1, 1}}}));
  app.outer.set_geometry(region);

  auto selected = std::make_unique<KittyDriver>();
  const auto capacity = selected->max_pinned_images();
  REQUIRE(capacity > 0);
  const Screen* painted = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) return;
    app.reserve_pins();
    painted = &screen;
    app.outer.draw(screen);
    REQUIRE(screen.text_at(1, 0) == "Q");
    Cell& cell = screen.at(1, 0);
    app.collect(app.outer);
    REQUIRE(cell == blank);

    const auto paint_s = [&](Screen& target, int x) {
      REQUIRE(target.write_text(x, 0, "S", Rgb{}, Rgb{}) == 1);
      REQUIRE(target.text_at(x, 0) == "S");
    };
    const auto fill_blank = [&](Screen& target, int x) {
      target.fill_rect(x, 0, 1, 1, blank.fg, blank.bg, blank.attrs);
      REQUIRE(target.at(x, 0) == blank);
    };

    switch (repaint) {
      case Repaint::Clear:
        paint_s(screen, 1);
        screen.clear();
        break;
      case Repaint::IntersectingFill:
        paint_s(screen, 1);
        fill_blank(screen, 1);
        break;
      case Repaint::DisjointFill:
        paint_s(screen, 2);
        fill_blank(screen, 2);
        break;
      case Repaint::OtherScreen: {
        Screen other = screen;
        paint_s(other, 1);
        other.clear();
        fill_blank(other, 1);
        break;
      }
      case Repaint::EqualCell: cell = blank; break;
    }
    CHECK(cell == blank);
  };

  int observed = 0;
  app.set_frame_observer([&](const FrameObservation& observation) {
    if (observed++ != 0) return;
    REQUIRE(observation.output_accepted);
    REQUIRE(painted);
    const bool erased =
        repaint == Repaint::Clear || repaint == Repaint::IntersectingFill;
    CHECK(painted->text_at(1, 0) == (erased ? "" : "Q"));
    CHECK((painted->at(1, 0) == blank) == erased);

    REQUIRE(app.sink.writes.size() == 1);
    const auto& wire = app.sink.writes.front();
    CHECK(tfsupport::total_data_transmits(wire) == static_cast<int>(capacity));
    CHECK(tfsupport::placements(wire).empty());
    tfsupport::TerminalGrid grid(12, 8);
    grid.feed(wire);
    CHECK(grid.at(1, 0).text == (erased ? " " : "Q"));
  });
  app.run(2, std::move(selected));

  CHECK(observed == 2);
  CHECK(app.plate.borrows.size() == 1);
  CHECK(app.plate.submissions.empty());
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().source == "kitty");
  CHECK(app.errors.front().message.find(
            "application-resident ids are unavailable") != std::string::npos);
}

TEST_CASE("ScrollView erases authored blanks in a refused ANSI crop",
          "[scrollview][pixels][ansi-blank-crop]") {
  enum class Scenario {
    Default,
    Styled,
    Covered,
    RefusedOverlap,
    SinkRefused,
    Moved
  };
  Scenario scenario = Scenario::Default;
  SECTION("default neighbor") {
  }
  SECTION("styled neighbor") {
    scenario = Scenario::Styled;
  }
  SECTION("a clean raster covers the authored blank") {
    scenario = Scenario::Covered;
  }
  SECTION("a refused overlap cannot cover the blank") {
    scenario = Scenario::RefusedOverlap;
  }
  SECTION("the sink refuses the first narrowed frame") {
    scenario = Scenario::SinkRefused;
  }
  SECTION("the crop moves away from the accepted footprint") {
    scenario = Scenario::Moved;
  }

  constexpr Rect producer{0, 0, 2, 1};
  constexpr Rect full{2, 1, 2, 1};
  constexpr int left = full.x;
  constexpr int right = left + 1;
  constexpr int row = full.y;
  constexpr std::string_view half_block = "\xE2\x96\x80";
  constexpr Rgb neighbor_fg{13, 87, 142};
  constexpr Rgb neighbor_bg{41, 22, 99};
  constexpr Attr neighbor_attrs = Attr::Italic | Attr::Underline;
  const auto partial = [](int frame) { return frame >= 2 && frame <= 4; };

  AnsiScrollSlot slot;
  auto& leaf = slot.leaf;
  leaf.art = tfsupport::solid(2, 2, Pixel{12, 34, 56, 255});
  leaf.art.at(1, 0) = leaf.art.at(1, 1) = Pixel{78, 90, 102, 255};

  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, producer}}));
  auto ansi = std::make_unique<AnsiRgbDriver>();
  REQUIRE(ansi->capabilities().truecolor);
  REQUIRE_FALSE(ansi->capabilities().kitty_graphics);
  REQUIRE(ansi->max_pinned_images() == 0);
  REQUIRE(leaf.placement.fit == PlacementFit::Stretch);
  REQUIRE(ansi->supports_image_placement(leaf.placement));
  REQUIRE_FALSE(
      ansi->supports_image_placement({.source = PixelRect{0, 0, 1, 1}}));

  constexpr Rect overlap{left, row, 1, 1};
  auto& control = app.control;
  control.set_geometry(overlap);
  control.art = tfsupport::solid(1, 2, Pixel{29, 137, 211, 255});
  control.art.at(0, 1) = Pixel{207, 53, 91, 255};
  if (scenario == Scenario::RefusedOverlap) {
    control.state.mode = PixelRegionMode::Immediate;
    control.art.at(0, 1).a = 0;
  }

  app.paint = [&](Screen& screen, int frame) {
    CAPTURE(frame);
    const bool narrow = partial(frame);
    const bool moved = narrow && scenario == Scenario::Moved;
    const Rect viewport =
        narrow ? Rect{moved ? left + 2 : left, row, 1, 1} : full;
    slot.region = moved ? Rect{0, 0, 3, 1} : producer;
    app.sink.refuse = frame == 2 && scenario == Scenario::SinkRefused;
    screen.write_text(left - 1, row, "S", Rgb{}, Rgb{});
    REQUIRE(std::as_const(screen).at(right, row) == Cell{});
    app.outer.set_geometry(viewport);
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(leaf.rect() == slot.region);
    REQUIRE(leaf.state.content_dirty == (frame == 0));
    REQUIRE(screen.text_at(viewport.x, row) == "Q");

    if (narrow) screen.at(viewport.x, row) = Cell{};
    if (narrow && scenario == Scenario::Styled)
      screen.write_text(right, row, "N", neighbor_fg, neighbor_bg,
                        neighbor_attrs);
    const Cell neighbor = std::as_const(screen).at(right, row);
    app.collect(app.outer);
    if (narrow) {
      CHECK(std::as_const(screen).at(viewport.x, row) == Cell{});
      CHECK(screen.text_at(viewport.x, row).empty());
      CHECK(std::as_const(screen).at(right, row) == neighbor);
    }
    if (scenario == Scenario::Covered) {
      control.draw(screen);
      app.collect(control);
    } else if (scenario == Scenario::RefusedOverlap && frame == 2) {
      app.collect(control);
    }
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const bool refused = frame == 2 && scenario == Scenario::SinkRefused;
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    REQUIRE(app.sink.accepted.size() == app.sink.writes.size());
    REQUIRE(observed.output_accepted == !refused);
    REQUIRE(app.sink.accepted.back() == !refused);
    const auto& wire = app.sink.writes.back();
    CHECK(observed.bytes.cells == wire.size());
    CHECK(observed.bytes.image_transmit == 0);
    CHECK(observed.bytes.image_edit == 0);
    require_ansi_vacated_cell_wire(wire);
    if (refused) {
      auto attempted = grid;
      attempted.feed(wire);
      CHECK(attempted.at(left, row).text == " ");
    } else {
      grid.feed(wire);
    }
    if (frame == 1 || frame == 4 || frame == 6 ||
        (frame == 3 && scenario != Scenario::SinkRefused))
      CHECK(wire.empty());
    if (partial(frame)) CHECK(wire.find(half_block) == std::string::npos);

    const auto check_cell = [&](int x, std::string_view text, int fg, int bg,
                                Attr attrs = Attr::None) {
      CAPTURE(x);
      const auto& cell = grid.at(x, row);
      CHECK(cell.text == text);
      CHECK(cell.fg == fg);
      CHECK(cell.bg == bg);
      CHECK(cell.attrs == attrs);
    };
    check_cell(left - 1, "S", 0, 0);
    if (scenario == Scenario::Covered)
      check_cell(left, half_block, 0x1d89d3, 0xcf355b);
    else if (!partial(frame) || refused)
      check_cell(left, half_block, 0x0c2238, 0x0c2238);
    else
      check_cell(left, " ", 0xe0e0f0, 0x0a0a14);
    if (!partial(frame) || refused)
      check_cell(right, half_block, 0x4e5a66, 0x4e5a66);
    else if (scenario == Scenario::Styled)
      check_cell(right, "N", 0x0d578e, 0x291663, neighbor_attrs);
    else
      check_cell(right, " ", 0xe0e0f0, 0x0a0a14);

    using RasterBorrow = std::pair<Rect, Extent>;
    using Submission = std::pair<Rect, std::uint64_t>;
    const std::size_t borrows = frame >= 5 ? 2 : 1;
    CHECK(leaf.encoded_borrows == std::vector<Rect>(borrows, producer));
    CHECK(leaf.borrows ==
          std::vector<RasterBorrow>(borrows, {producer, {2, 2}}));
    CHECK(leaf.submissions == std::vector<Submission>{{producer, 7}});
    if (scenario == Scenario::Covered) {
      CHECK(control.borrows == std::vector<RasterBorrow>{{overlap, {1, 2}}});
      CHECK(control.submissions == std::vector<Submission>{{overlap, 7}});
    }
  });
  app.run(scenario == Scenario::Covered ? 5 : 7, std::move(ansi));

  const bool extra_error =
      scenario == Scenario::RefusedOverlap || scenario == Scenario::SinkRefused;
  REQUIRE(app.errors.size() == (extra_error ? 2u : 1u));
  CHECK(app.errors[0].severity == Severity::Warning);
  CHECK(app.errors[0].source == "app");
  CHECK(app.errors[0].message ==
        "ScrollView pixel region: driver cannot honour the image placement");
  if (scenario == Scenario::RefusedOverlap) {
    CHECK(app.errors[1].severity == Severity::Warning);
    CHECK(app.errors[1].source == "ansi_rgb");
    CHECK(app.errors[1].message ==
          "draw_image: ansi_rgb refuses translucent RGBA");
    CHECK(control.submissions.empty());
  } else if (scenario == Scenario::SinkRefused) {
    CHECK(app.errors[1].severity == Severity::Warning);
    CHECK(app.errors[1].source == "sink");
    CHECK(app.errors[1].message == "refused");
  }
}

TEST_CASE("ScrollView pin refusal respects physical text and grid replacement",
          "[scrollview][pixels][scrollview-paint-cutoff]") {
  enum class Paint {
    Text,
    Clipped,
    Copy,
    Move,
    Detached,
    SelfCopy,
    Later,
    Clear,
    Fill
  };
  auto paint = Paint::Text;
  SECTION("text followed by a default cell") {
  }
  SECTION("clipped styled text and wide graphemes affect only painted cells") {
    paint = Paint::Clipped;
  }
  SECTION("copy assignment from a cleared same-sized screen") {
    paint = Paint::Copy;
  }
  SECTION("move assignment from a cleared same-sized screen") {
    paint = Paint::Move;
  }
  SECTION("mutating a detached copy leaves the physical fallback intact") {
    paint = Paint::Detached;
  }
  SECTION("self-assignment preserves the physical fallback") {
    paint = Paint::SelfCopy;
  }
  SECTION("a later collection can save a new fallback") {
    paint = Paint::Later;
  }
  SECTION("a clear replaces the grid without an earlier text write") {
    paint = Paint::Clear;
  }
  SECTION("a fill replaces one cell without an earlier text write") {
    paint = Paint::Fill;
  }

  constexpr Rect region{0, 0, 12, 2};
  constexpr Rect later_cell{5, 0, 1, 1};
  constexpr std::string_view wide = "界\u0301";
  constexpr std::string_view continuation{"\0", 1};
  const Cell blank;
  const bool assigned = paint == Paint::Copy || paint == Paint::Move;
  const bool collect_later = assigned || paint == Paint::Later;
  const bool grid_replaced = assigned || paint == Paint::Clear;
  const bool one_cell_replaced =
      paint == Paint::Text || paint == Paint::Later || paint == Paint::Fill;
  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(region.w, region.h, Pixel{100, 60, 30, 255});
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&app.plate, region}}));
  app.outer.set_geometry(region);
  if (collect_later) {
    app.hidden.art = tfsupport::solid(1, 1, Pixel{80, 130, 44, 255});
    REQUIRE(app.nested.set_items(
        std::array{ScrollViewItem{&app.hidden, {0, 0, 1, 1}}}));
    app.nested.set_geometry(later_cell);
  }

  auto selected = std::make_unique<KittyDriver>();
  const auto capacity = selected->max_pinned_images();
  REQUIRE(capacity > 0);
  const Screen* painted = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) return; // Drain the Kitty refusal events.
    painted = &screen;
    app.reserve_pins();
    if (collect_later) app.nested.draw(screen);
    app.outer.draw(screen);
    REQUIRE(screen.text_at(1, 0) == "Q");
    REQUIRE(screen.text_at(1, 1) == "Q");
    app.collect(app.outer);
    REQUIRE(screen.at(1, 0) == blank); // A mutable read preserves the fallback.

    switch (paint) {
      case Paint::Text:
      case Paint::Later:
        REQUIRE(screen.write_text(1, 0, "S", Rgb{}, Rgb{}) == 1);
        REQUIRE(screen.text_at(1, 0) == "S");
        screen.at(1, 0) = blank;
        break;
      case Paint::Clipped: {
        const std::array spans{TextSpan{"A界"}, TextSpan{std::string{wide}},
                               TextSpan{"S"}};
        REQUIRE(screen.write_styled(-2, 0, spans) == 4);
        REQUIRE(screen.text_at(0, 0) == " ");
        REQUIRE(screen.text_at(1, 0) == wide);
        REQUIRE(screen.text_at(2, 0) == continuation);
        REQUIRE(screen.text_at(3, 0) == "S");
        for (int x = 0; x < 4; ++x)
          screen.at(x, 0) = blank;
        REQUIRE(screen.write_text(11, 0, wide, Rgb{}, Rgb{}) == 1);
        REQUIRE(screen.text_at(11, 0) == " ");
        screen.at(11, 0) = blank;
        break;
      }
      case Paint::Copy:
      case Paint::Move:
      case Paint::Detached: {
        Screen other = screen;
        REQUIRE(other.write_text(1, 0, "S", Rgb{}, Rgb{}) == 1);
        other.clear();
        if (paint == Paint::Copy) screen = other;
        if (paint == Paint::Move) screen = std::move(other);
        break;
      }
      case Paint::SelfCopy: {
        const Screen& same = screen;
        screen = same;
        REQUIRE(screen.write_text(-2, 0, "S", Rgb{}, Rgb{}) == 0);
        break;
      }
      case Paint::Clear: screen.clear(); break;
      case Paint::Fill:
        screen.fill_rect(1, 0, 1, 1, blank.fg, blank.bg, blank.attrs);
        break;
    }
    REQUIRE(screen.at(1, 0) == blank);

    if (collect_later) {
      REQUIRE(screen.write_text(later_cell.x, later_cell.y, "R", Rgb{},
                                Rgb{}) == 1);
      app.collect(app.nested);
      REQUIRE(screen.at(later_cell.x, later_cell.y) == blank);
    }
  };

  int observed = 0;
  app.set_frame_observer([&](const FrameObservation& observation) {
    REQUIRE(observation.output_accepted);
    if (observed++ != 0) return;
    REQUIRE(painted);
    REQUIRE(app.sink.writes.size() == 1);
    const auto& wire = app.sink.writes.front();
    CHECK(tfsupport::total_data_transmits(wire) == static_cast<int>(capacity));
    CHECK(tfsupport::placements(wire).empty());
    tfsupport::TerminalGrid grid(12, 8);
    grid.feed(wire);
    for (int y = 0; y < region.h; ++y) {
      for (int x = 0; x < region.w; ++x) {
        CAPTURE(x, y);
        const bool edited =
            y == 0 && ((one_cell_replaced && x == 1) ||
                       (paint == Paint::Clipped && (x < 4 || x == 11)));
        std::string_view expected = grid_replaced || edited ? "" : "Q";
        if (collect_later && later_cell.contains(x, y)) expected = "R";
        CHECK(painted->text_at(x, y) == expected);
        CHECK((painted->at(x, y) == blank) == expected.empty());
        CHECK(grid.at(x, y).text == (expected.empty() ? " " : expected));
      }
    }
  });
  app.run(2, std::move(selected));

  CHECK(observed == 2);
  CHECK(app.plate.borrows.size() == 1);
  CHECK(app.plate.submissions.empty());
  CHECK(app.hidden.borrows.size() == (collect_later ? 1 : 0));
  CHECK(app.hidden.submissions.empty());
  REQUIRE(app.errors.size() == (collect_later ? 2 : 1));
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    CHECK(error.source == "kitty");
    CHECK(error.message.find("application-resident ids are unavailable") !=
          std::string::npos);
  }
}

TEST_CASE("ScrollView retires a refused ANSI crop after a physical clear",
          "[scrollview][pixels][ansi-raster-retirement][ansi-late-crop]") {
  enum class Scenario { Default, Styled, Moved, SinkRefused };
  auto scenario = Scenario::Default;
  SECTION("the vacated neighbor is blank") {
  }
  SECTION("the vacated neighbor is repainted") {
    scenario = Scenario::Styled;
  }
  SECTION("the refused crop moved") {
    scenario = Scenario::Moved;
  }
  SECTION("the attempted erase is refused by the sink") {
    scenario = Scenario::SinkRefused;
  }

  constexpr Rect producer{0, 0, 2, 1};
  constexpr Rect full{2, 1, 2, 1};
  constexpr int left = full.x;
  constexpr int right = left + 1;
  constexpr int row = full.y;
  constexpr std::string_view block = "\xE2\x96\x80";
  const auto narrowed = [](int frame) { return frame >= 2 && frame <= 4; };

  AnsiScrollSlot slot;
  auto& leaf = slot.leaf;
  slot.region = producer;
  leaf.art = tfsupport::solid(2, 2, Pixel{12, 34, 56, 255});
  leaf.art.at(1, 0) = leaf.art.at(1, 1) = Pixel{78, 90, 102, 255};
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, producer}}));
  auto ansi = std::make_unique<AnsiRgbDriver>();
  REQUIRE(ansi->supports_image_placement(leaf.placement));
  REQUIRE_FALSE(
      ansi->supports_image_placement({.source = PixelRect{0, 0, 1, 1}}));

  app.paint = [&](Screen& screen, int frame) {
    CAPTURE(frame);
    const bool narrow = narrowed(frame);
    const Rect viewport =
        narrow ? Rect{scenario == Scenario::Moved ? left + 3 : left, row, 1, 1}
               : full;
    app.sink.refuse = frame == 2 && scenario == Scenario::SinkRefused;
    app.outer.set_geometry(viewport);
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(leaf.rect() == producer);
    REQUIRE(screen.text_at(viewport.x, row) == "Q");
    app.collect(app.outer);
    if (narrow) {
      REQUIRE(screen.text_at(viewport.x, row) == "Q");
      screen.clear();
      if (scenario == Scenario::Styled)
        screen.write_text(right, row, "N", {13, 87, 142}, {41, 22, 99},
                          Attr::Italic | Attr::Underline);
      REQUIRE(screen.text_at(left, row).empty());
    }
    screen.write_text(left - 1, row, "S", Rgb{}, Rgb{});
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const bool refused = frame == 2 && scenario == Scenario::SinkRefused;
    REQUIRE(observed.output_accepted == !refused);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    REQUIRE(app.sink.accepted.back() == !refused);
    const auto& wire = app.sink.writes.back();
    CHECK(observed.bytes.cells == wire.size());
    require_ansi_vacated_cell_wire(wire);
    if (frame == 1 || frame == 4 || frame == 6 ||
        (frame == 3 && scenario != Scenario::SinkRefused))
      CHECK(wire.empty());

    auto attempted = grid;
    attempted.feed(wire);
    if (!refused) grid = attempted;
    CHECK(attempted.at(left - 1, row).text == "S");
    if (narrowed(frame)) {
      CHECK(attempted.at(left, row).text == " ");
      const auto& neighbor = attempted.at(right, row);
      if (scenario == Scenario::Styled) {
        CHECK(neighbor.text == "N");
        CHECK(neighbor.fg == 0x0d578e);
        CHECK(neighbor.bg == 0x291663);
        CHECK(neighbor.attrs == (Attr::Italic | Attr::Underline));
      } else {
        CHECK(neighbor.text == " ");
      }
    } else {
      CHECK(grid.at(left, row).text == block);
      CHECK(grid.at(left, row).fg == 0x0c2238);
      CHECK(grid.at(right, row).text == block);
      CHECK(grid.at(right, row).fg == 0x4e5a66);
    }
    if (refused) {
      CHECK(grid.at(left, row).text == block);
      CHECK(grid.at(right, row).text == block);
    }
    using Borrow = std::pair<Rect, Extent>;
    using Submission = std::pair<Rect, std::uint64_t>;
    CHECK(leaf.borrows ==
          std::vector<Borrow>(frame < 5 ? 1 : 2, {producer, {2, 2}}));
    CHECK(leaf.submissions == std::vector<Submission>{{producer, 7}});
  });

  app.run(7, std::move(ansi));
  CHECK(app.frame == 7);
  REQUIRE(app.errors.size() == (scenario == Scenario::SinkRefused ? 2u : 1u));
  CHECK(app.errors[0].source == "app");
  CHECK(app.errors[0].message ==
        "ScrollView pixel region: driver cannot honour the image placement");
  if (scenario == Scenario::SinkRefused) CHECK(app.errors[1].source == "sink");
}

namespace {

struct AnsiReplacementLeaf final : Widget {
  const Image opaque = tfsupport::solid(2, 2, Pixel{12, 34, 56, 255});
  const Image translucent = tfsupport::solid(2, 2, Pixel{12, 34, 56, 127});
  PixelRegionState state{PixelRegionMode::Persistent, true, 7};
  std::vector<std::pair<Rect, Extent>> borrows;
  std::vector<std::pair<Rect, std::uint64_t>> submissions;

  auto draw(Screen& screen) -> void override {
    screen.write_text(rect().x, rect().y, "QQ", {200, 200, 200}, Rgb{});
  }

  auto pixel_regions() -> std::vector<Rect> override { return {rect()}; }

  auto pixel_region_state(Rect) const noexcept -> PixelRegionState override {
    return state;
  }

  auto draw_pixels(Rect region, Extent extent) -> const Image* override {
    borrows.emplace_back(region, extent);
    return state.content_revision == 8 ? &translucent : &opaque;
  }

  auto pixel_region_submitted(Rect region, std::uint64_t revision) noexcept
      -> void override {
    submissions.emplace_back(region, revision);
    if (revision == state.content_revision) state.content_dirty = false;
  }

  auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
      -> void override {
    pixel_region_submitted(region, revision);
  }
};

} // namespace

TEST_CASE(
    "ScrollView retires an accepted ANSI raster when its replacement refuses",
    "[scrollview][pixels][ansi-raster-retirement][ansi-sync-refusal]") {
  enum class Scenario {
    Clear,
    Authored,
    SinkRefused,
    Retained,
    Submitted,
    Exact
  };
  auto scenario = Scenario::Clear;
  SECTION("the physical fallback is blank") {
  }
  SECTION("Q survives when the application keeps it") {
    scenario = Scenario::Authored;
  }
  SECTION("the sink refuses cleanup and accepts the retry") {
    scenario = Scenario::SinkRefused;
  }
  SECTION("a clean overlapping raster stays visible") {
    scenario = Scenario::Retained;
  }
  SECTION("a successful overlapping raster stays visible") {
    scenario = Scenario::Submitted;
  }
  SECTION("an Exact overlap covers only the cells it actually paints") {
    scenario = Scenario::Exact;
  }

  constexpr Rect producer{0, 0, 2, 1};
  constexpr Rect viewport{2, 1, 2, 1};
  constexpr Rect overlap{3, 1, 1, 1};
  constexpr std::string_view block = "\xE2\x96\x80";
  const bool authored = scenario == Scenario::Authored;
  const bool exact = scenario == Scenario::Exact;
  const bool covered = scenario == Scenario::Retained ||
                       scenario == Scenario::Submitted || exact;
  const Rect control_region = exact ? viewport : overlap;
  const bool recover =
      scenario == Scenario::Clear || scenario == Scenario::SinkRefused;
  const int drain_frame = authored ? 3 : recover ? 6 : 4;

  AnsiReplacementLeaf leaf;
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&leaf, producer}}));
  app.outer.set_geometry(viewport);
  app.control.set_geometry(control_region);
  if (exact) app.control.placement.fit = PlacementFit::Exact;
  app.control.art = tfsupport::solid(1, 2, Pixel{29, 137, 211, 255});
  const Screen* painted = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    if (frame == drain_frame) return;
    painted = &screen;
    app.sink.refuse = frame == 2 && scenario == Scenario::SinkRefused;
    if (frame == 2 || frame == 4)
      leaf.state = {PixelRegionMode::Persistent, true, frame == 2 ? 8u : 9u};

    app.outer.draw(screen);
    REQUIRE(leaf.rect() == producer);
    REQUIRE(screen.text_at(viewport.x, viewport.y) == "Q");
    REQUIRE(screen.text_at(overlap.x, overlap.y) == "Q");
    app.collect(app.outer);
    if (frame >= 2 && frame < 4 && !authored) {
      screen.clear();
      REQUIRE(screen.text_at(viewport.x, viewport.y).empty());
      REQUIRE(screen.text_at(overlap.x, overlap.y).empty());
    }
    if (covered && (scenario == Scenario::Retained || frame >= 2)) {
      if (!exact) app.control.draw(screen);
      app.collect(app.control);
    }
    screen.write_text(viewport.x - 1, viewport.y, "S", Rgb{}, Rgb{});
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const bool refused = frame == 2 && scenario == Scenario::SinkRefused;
    REQUIRE(observed.output_accepted == !refused);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    REQUIRE(app.sink.accepted.back() == !refused);
    if (frame == drain_frame) return;
    const auto& wire = app.sink.writes.back();
    CHECK(observed.bytes.cells == wire.size());
    require_ansi_vacated_cell_wire(wire);
    if (frame == 1 || frame == 5 ||
        (frame == 3 && scenario != Scenario::SinkRefused))
      CHECK(wire.empty());

    REQUIRE(painted);
    auto attempted = grid;
    attempted.feed(wire);
    if (!refused) grid = attempted;
    CHECK(attempted.at(viewport.x - 1, viewport.y).text == "S");
    const bool rejected_raster = frame >= 2 && frame < 4;
    for (int x = viewport.x; x <= overlap.x; ++x) {
      CAPTURE(x);
      const bool control_covers =
          x == control_region.x && covered &&
          (scenario == Scenario::Retained || rejected_raster);
      const auto& cell = attempted.at(x, viewport.y);
      if (!rejected_raster || control_covers) {
        CHECK(cell.text == block);
        CHECK(cell.fg == (control_covers ? 0x1d89d3 : 0x0c2238));
      } else {
        CHECK(painted->text_at(x, viewport.y) == (authored ? "Q" : ""));
        CHECK(cell.text == (authored ? "Q" : " "));
      }
      if (refused) CHECK(grid.at(x, viewport.y).text == block);
    }
    using Submission = std::pair<Rect, std::uint64_t>;
    if (frame < 4)
      CHECK(leaf.submissions == std::vector<Submission>{{producer, 7}});
    CHECK(leaf.state.content_dirty == rejected_raster);
  });

  app.run(drain_frame + 1, std::make_unique<AnsiRgbDriver>());
  CHECK(app.frame == drain_frame + 1);
  const bool sink_refused = scenario == Scenario::SinkRefused;
  REQUIRE(app.errors.size() == (sink_refused ? 2u : 1u));
  CHECK(app.errors[0].severity == Severity::Warning);
  CHECK(app.errors[0].source == "ansi_rgb");
  CHECK(app.errors[0].message ==
        "draw_image: ansi_rgb refuses translucent RGBA");
  if (sink_refused) CHECK(app.errors[1].source == "sink");
  using Borrow = std::pair<Rect, Extent>;
  using Submission = std::pair<Rect, std::uint64_t>;
  CHECK(leaf.borrows == std::vector<Borrow>(authored  ? 2
                                            : recover ? 4
                                                      : 3,
                                            {producer, {2, 2}}));
  if (recover)
    CHECK(leaf.submissions ==
          std::vector<Submission>{{producer, 7}, {producer, 9}});
  if (covered) {
    const Extent preferred{control_region.w, 2};
    CHECK(app.control.borrows ==
          std::vector<Borrow>{{control_region, preferred}});
    CHECK(app.control.submissions ==
          std::vector<Submission>{{control_region, 7}});
  }
}

namespace {

constexpr Rect ansi_producer{0, 0, 2, 1};
constexpr Rect ansi_full{2, 1, 2, 1};
constexpr std::string_view ansi_block{"\xE2\x96\x80"};
constexpr auto ansi_style = Attr::Italic | Attr::Underline;
constexpr Rgb ansi_fg{13, 87, 142};
constexpr Rgb ansi_bg{41, 22, 99};

struct AnsiCoverageLeaf final : Widget {
  const Image art;
  const Image rejected = tfsupport::solid(2, 2, Pixel{12, 34, 56, 127});
  PixelRegionState state{PixelRegionMode::Persistent, true, 7};
  ImagePlacementOptions placement{};
  std::vector<std::pair<Rect, Extent>> borrows;
  std::vector<std::pair<Rect, std::uint64_t>> acknowledgements;

  explicit AnsiCoverageLeaf(Image image) : art(std::move(image)) {}

  auto draw(Screen& screen) -> void override {
    for (int x = rect().x; x < rect().x + rect().w; ++x)
      screen.write_text(x, rect().y, "Q", ansi_fg, ansi_bg, ansi_style);
  }

  auto pixel_regions() -> std::vector<Rect> override { return {rect()}; }
  auto pixel_region_state(Rect) const noexcept -> PixelRegionState override {
    return state;
  }
  auto pixel_placement(Rect) const noexcept -> ImagePlacementOptions override {
    return placement;
  }
  auto draw_pixels(Rect region, Extent preferred) -> const Image* override {
    borrows.emplace_back(region, preferred);
    return state.content_revision == 8 ? &rejected : &art;
  }
  auto pixel_region_submitted(Rect region, std::uint64_t revision) noexcept
      -> void override {
    acknowledgements.emplace_back(region, revision);
    if (state.content_revision == revision) state.content_dirty = false;
  }

  auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
      -> void override {
    pixel_region_submitted(region, revision);
  }
};

auto coverage_frame(ScrollPixelApp& app, tfsupport::TerminalGrid& grid,
                    const FrameObservation& observation, bool accepted = true)
    -> const std::string& {
  REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
  REQUIRE(observation.output_accepted == accepted);
  REQUIRE(app.sink.accepted.back() == accepted);
  const auto& wire = app.sink.writes.back();
  require_ansi_vacated_cell_wire(wire);
  if (accepted) grid.feed(wire);
  return wire;
}

auto check_ansi_authored(const Screen& screen,
                         const tfsupport::TerminalGrid& grid, int x,
                         std::string_view text) -> void {
  const auto& cell = grid.at(x, 1);
  CHECK(screen.text_at(x, 1) == text);
  CHECK(cell.text == text);
  CHECK(cell.fg == 0x0d578e);
  CHECK(cell.bg == 0x291663);
  CHECK(cell.attrs == ansi_style);
}

auto check_ansi_blank(const Screen& screen, const tfsupport::TerminalGrid& grid,
                      int x) -> void {
  const auto rgb = [](Rgb color) {
    return (static_cast<int>(color.r) << 16) |
           (static_cast<int>(color.g) << 8) | color.b;
  };
  const auto& logical = screen.at(x, 1);
  const auto& physical = grid.at(x, 1);
  CHECK(logical.blank());
  CHECK(physical.text == " ");
  CHECK(physical.fg == rgb(logical.fg));
  CHECK(physical.bg == rgb(logical.bg));
  CHECK(physical.attrs == logical.attrs);
}

auto check_ansi_raster(const tfsupport::TerminalGrid& grid, int x,
                       int color = 0x0c2238) -> void {
  CHECK(grid.at(x, 1).text == ansi_block);
  CHECK(grid.at(x, 1).fg == color);
  CHECK(grid.at(x, 1).bg == color);
  CHECK(grid.at(x, 1).attrs == Attr{});
}

} // namespace

TEST_CASE("ScrollView reconciles the accepted ANSI footprint after final paint",
          "[scrollview][pixels][ansi-accepted-footprint]") {
  enum class Transition { Styled, ChangedText, Unsupported, Move };
  auto transition = Transition::Styled;
  SECTION("an unchanged styled cell was hidden by the raster") {
  }
  SECTION("changed styled text is emitted by the normal diff") {
    transition = Transition::ChangedText;
  }
  SECTION("unsupported placement after full acceptance") {
    transition = Transition::Unsupported;
  }
  SECTION("successful movement leaves one previously covered cell") {
    transition = Transition::Move;
  }

  const bool moves = transition == Transition::Move;
  const bool unsupported = transition == Transition::Unsupported;
  const bool styled = !moves && !unsupported;
  AnsiCoverageLeaf leaf(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  ScrollPixelApp app;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&leaf, ansi_producer}}));
  const Screen* final = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    final = &screen;
    const Rect view = frame == 0    ? ansi_full
                      : moves       ? Rect{3, 1, 2, 1}
                      : unsupported ? ansi_full
                                    : Rect{2, 1, 1, 1};
    if (unsupported && frame == 1)
      leaf.placement.source = PixelRect{0, 0, 1, 1};
    app.outer.set_geometry(view);
    app.outer.draw(screen);
    REQUIRE(leaf.rect() == ansi_producer);
    app.collect(app.outer);
    if (frame != 0) screen.clear();
    if (styled) {
      const auto text =
          frame != 0 && transition == Transition::ChangedText ? "T" : "S";
      screen.write_text(2, 1, text, ansi_fg, ansi_bg, ansi_style);
    }
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    REQUIRE(final);
    if (frame == 0) {
      check_ansi_raster(grid, 2);
      check_ansi_raster(grid, 3);
      if (styled) CHECK(final->text_at(2, 1) == "S");
    } else {
      if (styled) {
        check_ansi_authored(*final, grid, 2,
                            transition == Transition::ChangedText ? "T" : "S");
      } else {
        check_ansi_blank(*final, grid, 2);
      }
      if (moves) {
        check_ansi_raster(grid, 3);
        check_ansi_raster(grid, 4);
      } else {
        check_ansi_blank(*final, grid, 3);
      }
    }
    if (frame == 2) CHECK(wire.empty());
    CHECK(leaf.borrows.size() == (moves && frame > 0 ? 2u : 1u));
    CHECK(leaf.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
  });
  app.run(3, std::make_unique<AnsiRgbDriver>());
  REQUIRE(app.errors.size() == (moves ? 0u : 1u));
  if (!moves) {
    CHECK(app.errors.front().severity == Severity::Warning);
    CHECK(app.errors.front().source == "app");
    CHECK(app.errors.front().message ==
          "ScrollView pixel region: driver cannot honour the image placement");
  }
}

TEST_CASE("ScrollView repairs fallback against actual ANSI overlap",
          "[scrollview][pixels][ansi-accepted-overlap]") {
  bool wide_exact = false;
  SECTION("an ordinary Exact raster paints less than its destination") {
    wide_exact = true;
  }
  SECTION("a destination matching the Exact footprint permits repair") {
  }
  const Rect ordinary = wide_exact ? ansi_full : Rect{2, 1, 1, 1};
  AnsiCoverageLeaf lower(tfsupport::solid(1, 2, Pixel{29, 137, 211, 255}));
  AnsiCoverageLeaf upper(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  lower.set_geometry(ordinary);
  lower.placement.fit = PlacementFit::Exact;
  lower.state.mode = PixelRegionMode::Immediate;
  ScrollPixelApp app;
  app.outer.set_geometry(ansi_full);
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&upper, ansi_producer}}));
  const Screen* final = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    final = &screen;
    if (frame == 1) upper.state = {PixelRegionMode::Persistent, true, 8};
    app.collect(lower);
    app.outer.draw(screen);
    REQUIRE(screen.text_at(2, 1) == "Q");
    REQUIRE(screen.text_at(3, 1) == "Q");
    app.collect(app.outer);
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame, wide_exact);
    coverage_frame(app, grid, observed);
    REQUIRE(final);
    if (frame == 0) {
      check_ansi_raster(grid, 2);
      check_ansi_raster(grid, 3);
    } else {
      check_ansi_raster(grid, 2, 0x1d89d3);
      check_ansi_authored(*final, grid, 3, "Q");
    }
    CHECK(lower.borrows.size() == static_cast<std::size_t>(frame + 1));
    CHECK(lower.acknowledgements.empty());
    CHECK(upper.borrows.size() == static_cast<std::size_t>(frame + 1));
    CHECK(upper.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
    CHECK(upper.state.content_dirty == (frame > 0));
  });
  app.run(3, std::make_unique<AnsiRgbDriver>());
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().source == "ansi_rgb");
}

TEST_CASE("ScrollView retries a refused clean ANSI recovery without "
          "acknowledging content",
          "[scrollview][pixels][ansi-accepted-recovery]") {
  bool sink_refusal = true;
  SECTION("a refused write leaves the accepted cleanup in place") {
  }
  SECTION("accepting the first clean recovery needs no retry") {
    sink_refusal = false;
  }
  AnsiCoverageLeaf leaf(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  ScrollPixelApp app;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&leaf, ansi_producer}}));
  const Screen* final = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    final = &screen;
    app.sink.refuse = sink_refusal && frame == 2;
    app.outer.set_geometry(frame == 1 ? Rect{2, 1, 1, 1} : ansi_full);
    app.outer.draw(screen);
    app.collect(app.outer);
    if (frame == 1) screen.clear();
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame, sink_refusal);
    const bool refused = sink_refusal && frame == 2;
    const auto& wire = coverage_frame(app, grid, observed, !refused);
    REQUIRE(final);
    for (int x = 2; x <= 3; ++x) {
      CHECK(final->text_at(x, 1).empty());
      if (frame == 1 || refused)
        check_ansi_blank(*final, grid, x);
      else
        check_ansi_raster(grid, x);
    }
    if (refused) {
      auto attempted = grid;
      attempted.feed(wire);
      check_ansi_raster(attempted, 2);
      check_ansi_raster(attempted, 3);
    }
    if (frame == 4 || (!sink_refusal && frame == 3)) CHECK(wire.empty());
    CHECK(leaf.borrows.size() == (frame < 2                    ? 1u
                                  : sink_refusal && frame >= 3 ? 3u
                                                               : 2u));
    CHECK(leaf.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
    CHECK_FALSE(leaf.state.content_dirty);
  });
  app.run(5, std::make_unique<AnsiRgbDriver>());
  REQUIRE(app.errors.size() == (sink_refusal ? 2u : 1u));
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().source == "app");
  if (sink_refusal) CHECK(app.errors.back().source == "sink");
}
#include <catch2/generators/catch_generators.hpp>

TEST_CASE("ScrollView restores a retained ANSI raster after the covering "
          "writer retires",
          "[scrollview][pixels][ansi-owner-retirement]") {
  const auto column = GENERATE(2, 3);
  const bool upper_last = GENERATE(false, true);
  const bool refuse_write = GENERATE(false, true);
  CAPTURE(column, upper_last, refuse_write);
  const Rect lower_rect{column, 1, 1, 1};
  AnsiCoverageLeaf lower(tfsupport::solid(1, 2, Pixel{29, 137, 211, 255}));
  AnsiCoverageLeaf upper(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  lower.set_geometry(lower_rect);
  lower.placement.fit = PlacementFit::Exact;
  ScrollPixelApp app;
  app.outer.set_geometry(ansi_full);
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&upper, ansi_producer}}));
  const Screen* final = nullptr;
  std::size_t borrows_before_stable = 0;
  app.paint = [&](Screen& screen, int frame) {
    final = &screen;
    app.sink.refuse = refuse_write && frame == 1;
    if (frame == 1) upper.state = {PixelRegionMode::Persistent, true, 8};
    const auto draw_lower = [&] {
      lower.draw(screen);
      app.collect(lower);
    };
    if (upper_last) draw_lower();
    app.outer.draw(screen);
    app.collect(app.outer);
    if (!upper_last) draw_lower();
    if (frame > 0) screen.clear();
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const bool refused = refuse_write && frame == 1;
    const auto& wire = coverage_frame(app, grid, observed, !refused);
    const int other = column == 2 ? 3 : 2;
    if (frame == 0 || refused) {
      check_ansi_raster(grid, column, upper_last ? 0x0c2238 : 0x1d89d3);
      check_ansi_raster(grid, other);
      if (refused) {
        auto attempted = grid;
        attempted.feed(wire);
        check_ansi_raster(attempted, column, 0x1d89d3);
        check_ansi_blank(*final, attempted, other);
      }
    } else {
      check_ansi_raster(grid, column, 0x1d89d3);
      check_ansi_blank(*final, grid, other);
    }
    if (frame == 2) borrows_before_stable = lower.borrows.size();
    if (frame == 3) {
      CHECK(wire.empty());
      CHECK(lower.borrows.size() == borrows_before_stable);
    }
    CHECK(lower.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{lower_rect, 7}});
    CHECK(upper.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
    if (!upper_last && !refuse_write) CHECK(lower.borrows.size() == 1);
  });
  app.run(4, std::make_unique<AnsiRgbDriver>());
  REQUIRE(app.errors.size() == (refuse_write ? 2u : 1u));
  CHECK(app.errors.front().source == "ansi_rgb");
  if (refuse_write) CHECK(app.errors.back().source == "sink");
}

TEST_CASE("ScrollView ANSI exit reconciles its accepted footprint",
          "[scrollview][pixels][ansi-owner-exits]") {
  const bool offscreen = GENERATE(true, false);
  const bool refuse_write = GENERATE(false, true);
  CAPTURE(offscreen, refuse_write);
  AnsiCoverageLeaf leaf(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  ScrollPixelApp app;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&leaf, ansi_producer}}));
  const Screen* final = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    final = &screen;
    const bool exits = frame == 1 || frame == 2;
    app.sink.refuse = refuse_write && frame == 1;
    leaf.placement.fit =
        !offscreen && exits ? PlacementFit::Exact : PlacementFit::Stretch;
    app.outer.set_geometry(offscreen && exits ? Rect{12, 1, 2, 1} : ansi_full);
    app.outer.draw(screen);
    app.collect(app.outer);
    if (exits) screen.clear();
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const bool refused = refuse_write && frame == 1;
    const auto& wire = coverage_frame(app, grid, observed, !refused);
    for (int x : {2, 3}) {
      if (frame == 0 || refused || frame >= 3)
        check_ansi_raster(grid, x);
      else
        check_ansi_blank(*final, grid, x);
      if (refused) {
        auto attempted = grid;
        attempted.feed(wire);
        check_ansi_blank(*final, attempted, x);
      }
    }
    if (frame == 4 || (!refuse_write && frame == 2)) CHECK(wire.empty());
    if (!offscreen) {
      CHECK(leaf.acknowledgements ==
            std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
    }
  });
  app.run(5, std::make_unique<AnsiRgbDriver>());
  if (!offscreen) {
    REQUIRE_FALSE(app.errors.empty());
    CHECK(app.errors.front().message ==
          "ScrollView pixel region: Exact coverage requires measured driver "
          "cell geometry");
  }
}

TEST_CASE(
    "ScrollView restores a clean ANSI raster overwritten by the cell diff",
    "[scrollview][pixels][ansi-owner-cell-diff]") {
  AnsiCoverageLeaf leaf(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  ScrollPixelApp app;
  app.outer.set_geometry(ansi_full);
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&leaf, ansi_producer}}));
  app.paint = [&](Screen& screen, int frame) {
    app.outer.draw(screen);
    app.collect(app.outer);
    if (frame == 0) screen.write_text(2, 1, "S", ansi_fg, ansi_bg, ansi_style);
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    check_ansi_raster(grid, 2);
    check_ansi_raster(grid, 3);
    if (frame == 2) CHECK(wire.empty());
    CHECK(leaf.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
  });
  app.run(3, std::make_unique<AnsiRgbDriver>());
  CHECK(app.errors.empty());
}

TEST_CASE("ScrollView movement repaints only newly exposed ANSI runs",
          "[scrollview][pixels][ansi-owner-move]") {
  constexpr Rect lower_rect{2, 1, 4, 1};
  constexpr Rect upper_slot{0, 0, 3, 1};
  constexpr Rect cap_rect{4, 1, 1, 1};
  constexpr Pixel blue{29, 137, 211, 255};
  constexpr Pixel green{18, 121, 77, 255};
  constexpr Pixel red{174, 43, 38, 255};
  const bool encoded = GENERATE(false, true);
  CAPTURE(encoded);
  PixelLeaf lower;
  lower.art = Image{3, 2, {blue, green, red, blue, green, red}};
  lower.opaque = encoded;
  lower.opaque_art = {
      ImageFormat::Rgba32, std::as_bytes(lower.art.pixels()), {3, 2}};
  AnsiCoverageLeaf upper(tfsupport::solid(3, 2, Pixel{12, 34, 56, 255}));
  AnsiCoverageLeaf cap(tfsupport::solid(1, 2, Pixel{216, 171, 43, 255}));
  lower.set_geometry(lower_rect);
  cap.set_geometry(cap_rect);
  cap.placement.fit = PlacementFit::Exact;
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&upper, upper_slot}}));
  app.paint = [&](Screen& screen, int frame) {
    lower.draw(screen);
    app.collect(lower);
    app.outer.set_geometry(frame == 0 ? Rect{3, 1, 3, 1} : Rect{6, 1, 3, 1});
    app.outer.draw(screen);
    app.collect(app.outer);
    cap.draw(screen);
    app.collect(cap);
    screen.clear();
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    check_ansi_raster(grid, 2, 0x1d89d3);
    check_ansi_raster(grid, 4, 0xd8ab2b);
    check_ansi_raster(grid, 3, frame == 0 ? 0x0c2238 : 0x1d89d3);
    check_ansi_raster(grid, 5, frame == 0 ? 0x0c2238 : 0xae2b26);
    if (frame > 0)
      for (int x = 6; x <= 8; ++x)
        check_ansi_raster(grid, x);
    if (frame == 1) {
      std::size_t blocks = 0;
      for (auto at = wire.find(ansi_block); at != std::string::npos;
           at = wire.find(ansi_block, at + ansi_block.size()))
        ++blocks;
      CHECK(blocks == 5); // Three moved cells and two exposed cells.
    }
    if (frame == 2) CHECK(wire.empty());
    const auto expected_borrows = frame == 0 ? 1u : 2u;
    CHECK(lower.borrows.size() == (encoded ? 0u : expected_borrows));
    CHECK(lower.encoded_borrows.size() == (encoded ? expected_borrows : 1u));
    CHECK(cap.borrows.size() == 1);
    CHECK(lower.submissions ==
          std::vector<std::pair<Rect, std::uint64_t>>{{lower_rect, 7}});
    CHECK(upper.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{upper_slot, 7}});
    CHECK(cap.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{cap_rect, 7}});
  });
  app.run(3, std::make_unique<AnsiRgbDriver>());
  CHECK(app.errors.empty());
}

namespace {

constexpr std::string_view coverage_wide = "界";

auto wide_coverage_frame(ScrollPixelApp& app, tfsupport::TerminalGrid& grid,
                         const FrameObservation& observed)
    -> const std::string& {
  REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
  REQUIRE(observed.output_accepted);
  REQUIRE(app.sink.accepted.back());
  const auto& wire = app.sink.writes.back();
  // TerminalGrid accepts ASCII only for text. Preserve the cursor width and
  // identify both cells of this fixture's sole wide glyph.
  std::string projected = wire;
  for (auto at = projected.find(coverage_wide); at != std::string::npos;
       at = projected.find(coverage_wide, at + 2))
    projected.replace(at, coverage_wide.size(), "[]");
  require_ansi_vacated_cell_wire(projected);
  grid.feed(projected);
  return wire;
}

struct UnavailableAnsiLeaf final : Widget {
  const Image art = tfsupport::solid(1, 2, Pixel{29, 137, 211, 255});
  PixelRegionState state{PixelRegionMode::Persistent, true, 7};
  bool available{true};
  int borrows{0};
  int acknowledgements{0};

  auto draw(Screen& screen) -> void override {
    screen.write_text(rect().x, rect().y, "L", ansi_fg, ansi_bg, ansi_style);
  }

  auto pixel_regions() -> std::vector<Rect> override { return {rect()}; }

  auto pixel_region_state(Rect) const noexcept -> PixelRegionState override {
    return state;
  }

  auto draw_pixels(Rect, Extent) -> const Image* override {
    ++borrows;
    return available ? &art : nullptr;
  }

  auto pixel_region_submitted(Rect, std::uint64_t revision) noexcept
      -> void override {
    ++acknowledgements;
    if (revision == state.content_revision) state.content_dirty = false;
  }

  auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
      -> void override {
    pixel_region_submitted(region, revision);
  }
};

} // namespace

TEST_CASE("ScrollView clears a vacated ANSI half-block at a wide glyph edge",
          "[scrollview][pixels][ansi-repair-wide-edge]") {
  const int direction = GENERATE(-1, 1);
  AnsiCoverageLeaf leaf(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  ScrollPixelApp app;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&leaf, ansi_producer}}));
  const Screen* final = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    final = &screen;
    if (frame < 3) {
      app.outer.set_geometry({2 + (frame == 0 ? 0 : direction), 1, 2, 1});
      app.outer.draw(screen);
      app.collect(app.outer);
    }
    // This is application paint after collection. It remains the same
    // logical grapheme even though raster coverage moves across it.
    screen.write_text(2, 1, coverage_wide, ansi_fg, ansi_bg, ansi_style);
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame, direction);
    const auto& wire = wide_coverage_frame(app, grid, observed);
    REQUIRE(final);
    CHECK(final->text_at(2, 1) == coverage_wide);
    CHECK(final->text_at(3, 1) == std::string_view("\0", 1));
    if (frame == 0) {
      check_ansi_raster(grid, 2);
      check_ansi_raster(grid, 3);
    } else if (frame < 3) {
      const int vacated = direction > 0 ? 2 : 3;
      CHECK(grid.at(vacated, 1).text == " ");
      check_ansi_raster(grid, 2 + direction);
      check_ansi_raster(grid, 3 + direction);
      CHECK(wire.find(coverage_wide) == std::string::npos);
    } else {
      CHECK(grid.at(2, 1).text == "[");
      CHECK(grid.at(3, 1).text == "]");
      CHECK(grid.at(2, 1).fg == 0x0d578e);
      CHECK(grid.at(2, 1).bg == 0x291663);
      CHECK(grid.at(2, 1).attrs == ansi_style);
    }
    if (frame == 2 || frame == 4) CHECK(wire.empty());
    CHECK(leaf.borrows.size() == (frame == 0 ? 1u : 2u));
    CHECK(leaf.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
  });
  app.run(5, std::make_unique<AnsiRgbDriver>());
  CHECK(app.errors.empty());
}

TEST_CASE("ScrollView restores its authored cells when retained ANSI repair "
          "has no pixels",
          "[scrollview][pixels][ansi-repair-unavailable]") {
  const bool refuse_writes = GENERATE(false, true);
  constexpr Rect slot{0, 0, 1, 1};
  UnavailableAnsiLeaf lower_leaf;
  AnsiCoverageLeaf upper_leaf(tfsupport::solid(1, 2, Pixel{12, 34, 56, 255}));
  ScrollPixelApp app;
  ScrollView lower;
  lower.set_geometry({2, 1, 1, 1});
  app.outer.set_geometry({2, 1, 1, 1});
  REQUIRE(lower.set_items(std::array{ScrollViewItem{&lower_leaf, slot}}));
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&upper_leaf, slot}}));
  const Screen* final = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    final = &screen;
    lower_leaf.available = frame == 0 || frame >= 4;
    app.sink.refuse = refuse_writes && (frame == 1 || frame == 4);
    lower.draw(screen);
    app.collect(lower);
    if (frame == 0) {
      app.outer.draw(screen);
      app.collect(app.outer);
    }
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const bool refused = refuse_writes && (frame == 1 || frame == 4);
    CAPTURE(frame, refuse_writes);
    const auto& wire = coverage_frame(app, grid, observed, !refused);
    REQUIRE(final);
    auto attempted = grid;
    if (refused) attempted.feed(wire);
    if (frame == 0) {
      check_ansi_raster(grid, 2);
    } else if (frame < 4) {
      check_ansi_authored(*final, attempted, 2, "L");
      if (refused) check_ansi_raster(grid, 2);
    } else {
      check_ansi_raster(attempted, 2, 0x1d89d3);
      if (refused) {
        // App built the recovery frame, but it has not changed the terminal.
        const auto& accepted = grid.at(2, 1);
        CHECK(accepted.text == "L");
        CHECK(accepted.fg == 0x0d578e);
        CHECK(accepted.bg == 0x291663);
        CHECK(accepted.attrs == ansi_style);
      }
    }
    if (frame == 6 || (frame == 5 && !refuse_writes)) CHECK(wire.empty());
    const int expected_borrows = frame < 5 ? frame + 1 : refuse_writes ? 6 : 5;
    CHECK(lower_leaf.borrows == expected_borrows);
    CHECK(lower_leaf.acknowledgements == 1);
    const auto warnings =
        std::ranges::count_if(app.errors, [](const ErrorEvent& error) {
          return error.source != "sink" && error.severity == Severity::Warning;
        });
    CHECK(warnings == (frame >= 2 ? 1 : 0));
  });
  app.run(7, std::make_unique<AnsiRgbDriver>());
  CHECK(app.errors.size() == (refuse_writes ? 3u : 1u));
}

TEST_CASE("ScrollView compares measured ANSI Exact coverage before borrowing",
          "[scrollview][pixels][ansi-repair-exact-borrow]") {
  const bool damaged = GENERATE(false, true);
  AnsiCoverageLeaf leaf(tfsupport::solid(1, 2, Pixel{12, 34, 56, 255}));
  leaf.placement.fit = PlacementFit::Exact;
  ScrollPixelApp app;
  app.outer.set_geometry(ansi_full);
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&leaf, ansi_producer}}));
  const Screen* final = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    final = &screen;
    app.outer.draw(screen);
    app.collect(app.outer);
    if (damaged && frame == 0)
      screen.write_text(2, 1, "D", ansi_fg, ansi_bg, ansi_style);
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame, damaged);
    const auto& wire = coverage_frame(app, grid, observed);
    REQUIRE(final);
    check_ansi_raster(grid, 2);
    check_ansi_authored(*final, grid, 3, "Q");
    if (frame > 0 && (!damaged || frame > 1)) CHECK(wire.empty());
    CHECK(leaf.borrows.size() == (damaged && frame > 0 ? 2u : 1u));
    CHECK(leaf.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
  });
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  app.run(3, std::move(driver));
  CHECK(app.errors.empty());
}

TEST_CASE(
    "ScrollView retries the upper ordinary ANSI writer after lower recovery",
    "[scrollview][pixels][ansi-retry-order]") {
  constexpr Rect cell{2, 1, 1, 1};
  constexpr Rect slot{0, 0, 1, 1};
  constexpr int a_color = 0x194271;
  constexpr int b_color = 0x1d89d3;
  constexpr int c_color = 0x0c2238;
  AnsiCoverageLeaf a(tfsupport::solid(1, 2, Pixel{25, 66, 113, 255}));
  UnavailableAnsiLeaf b;
  AnsiCoverageLeaf c(tfsupport::solid(1, 2, Pixel{12, 34, 56, 255}));
  a.set_geometry(cell);
  b.set_geometry(cell);
  ScrollPixelApp app;
  app.outer.set_geometry(cell);
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, slot}}));
  app.paint = [&](Screen& screen, int frame) {
    b.available = frame != 1;
    a.draw(screen);
    app.collect(a);
    b.draw(screen);
    app.collect(b);
    if (frame == 0) {
      app.outer.draw(screen);
      app.collect(app.outer);
    }
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    check_ansi_raster(grid, cell.x,
                      frame == 0   ? c_color
                      : frame == 1 ? a_color
                                   : b_color);
    CHECK(a.borrows.size() == (frame == 0 ? 1u : 2u));
    CHECK(b.borrows == std::min(frame + 1, 3));
    CHECK(a.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{cell, 7}});
    CHECK(b.acknowledgements == 1);
    CHECK(c.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{slot, 7}});
    if (frame == 3) CHECK(wire.empty());
  });
  app.run(4, std::make_unique<AnsiRgbDriver>());
}

TEST_CASE("ScrollView repairs an ordinary ANSI raster erased by a refused "
          "speculative blank",
          "[scrollview][pixels][ansi-speculative-damage]") {
  const bool refuse = GENERATE(false, true);
  enum class Scenario { Damage, NoOrdinary, EqualShadow, Repaint };
  Scenario scenario = Scenario::Damage;
  SECTION("the speculative blank erases an ordinary raster") {
  }
  SECTION("without an ordinary raster the original fallback is restored") {
    scenario = Scenario::NoOrdinary;
  }
  SECTION("an unchanged shadow leaves the ordinary raster intact") {
    scenario = Scenario::EqualShadow;
  }
  SECTION("an explicit repaint supersedes the speculative blank") {
    scenario = Scenario::Repaint;
  }
  const bool ordinary = scenario != Scenario::NoOrdinary;
  constexpr Rect cell{2, 1, 1, 1};
  constexpr int ordinary_color = 0x1d89d3;
  UnavailableAnsiLeaf lower;
  AnsiCoverageLeaf upper(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  lower.set_geometry(cell);
  upper.state.content_revision = 8;
  ScrollPixelApp app;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&upper, ansi_producer}}));
  const Screen* projected = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    projected = &screen;
    app.sink.refuse = refuse && frame == 1;
    if (ordinary) {
      lower.draw(screen);
      app.collect(lower);
    }
    app.outer.set_geometry(
        frame == 0 ? Rect{scenario == Scenario::EqualShadow ? 3 : 2, 1, 1, 1}
                   : ansi_full);
    app.outer.draw(screen);
    app.collect(app.outer);
    if (frame > 0) {
      CHECK(std::as_const(screen).at(2, 1) == Cell{});
      CHECK(std::as_const(screen).at(3, 1) == Cell{});
      if (scenario == Scenario::Repaint) {
        const Cell blank;
        screen.fill_rect(2, 1, 1, 1, blank.fg, blank.bg, blank.attrs);
      }
    }
  };
  tfsupport::TerminalGrid grid(12, 8);
  int prior_lower_borrows = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const bool rejected = refuse && frame == 1;
    CAPTURE(frame, refuse, scenario);
    auto attempted = grid;
    const auto& wire = coverage_frame(app, grid, observed, !rejected);
    REQUIRE(projected);
    if (scenario == Scenario::Repaint) {
      const int borrow_delta = lower.borrows - prior_lower_borrows;
      prior_lower_borrows = lower.borrows;
      CAPTURE(borrow_delta);
      CHECK(lower.acknowledgements == 1);
      CHECK_FALSE(lower.state.content_dirty);
      CHECK(upper.acknowledgements.empty());
      check_ansi_raster(grid, 2, ordinary_color);
      if (frame == 0) {
        CHECK(projected->text_at(2, 1) == "Q");
        CHECK(grid.at(3, 1).text == " ");
        CHECK(borrow_delta == 1);
        return;
      }

      CHECK(projected->at(2, 1) == Cell{});
      CHECK(projected->text_at(2, 1).empty());
      const auto& logical_neighbor = projected->at(3, 1);
      CHECK(logical_neighbor.fg == ansi_fg);
      CHECK(logical_neighbor.bg == ansi_bg);
      CHECK(logical_neighbor.attrs == ansi_style);

      // Start from the accepted cursor and rendition to expose any
      // damage before the raster replay.
      const std::string_view bytes = wire;
      const auto replay = bytes.find(ansi_block);
      auto before_replay = attempted;
      before_replay.feed(bytes.substr(0, replay));
      const bool damaged = before_replay.at(2, 1).text != ansi_block;
      const bool forced_repaint = refuse && frame == 2;
      const bool needs_replay = damaged || forced_repaint;
      CAPTURE(damaged, forced_repaint, replay);
      if (damaged) check_ansi_blank(*projected, before_replay, 2);
      CHECK(borrow_delta == (needs_replay ? 1 : 0));
      CHECK((replay != std::string_view::npos) == needs_replay);
      if (replay != std::string_view::npos) {
        // The prefix leaves the cursor at the block's actual destination.
        before_replay.feed("#");
        CHECK(before_replay.at(2, 1).text == "#");
        CHECK(bytes.find(ansi_block, replay + ansi_block.size()) ==
              std::string_view::npos);
      }

      if (rejected) {
        attempted.feed(wire);
        check_ansi_raster(attempted, 2, ordinary_color);
        check_ansi_authored(*projected, attempted, 3, "Q");
        CHECK(grid.at(3, 1).text == " ");
      } else {
        check_ansi_authored(*projected, grid, 3, "Q");
      }
      if (frame >= (refuse ? 3 : 2)) CHECK(wire.empty());
      return;
    }

    if (rejected)
      attempted.feed(wire);
    else
      attempted = grid;
    if (frame == 0) {
      CHECK(projected->text_at(2, 1) ==
            (scenario == Scenario::EqualShadow ? "" : "Q"));
      CHECK(lower.borrows == (ordinary ? 1 : 0));
    } else {
      check_ansi_authored(*projected, attempted, 3, "Q");
      if (ordinary) {
        // The renderer sees a blank under the lower raster. Its refused
        // neighbor must end the frame with authored text in the shadow.
        CHECK(projected->text_at(2, 1).empty());
        check_ansi_raster(attempted, 2, ordinary_color);
        if (frame == 1)
          CHECK(lower.borrows == (scenario == Scenario::Damage ? 2 : 1));
        if (frame > 1 && !refuse && scenario == Scenario::EqualShadow)
          CHECK(lower.borrows == 1);
      } else {
        check_ansi_authored(*projected, attempted, 2, "Q");
      }
    }
    if (ordinary) check_ansi_raster(grid, 2, ordinary_color);
    if (frame == 0 || rejected)
      CHECK(grid.at(3, 1).text ==
            (scenario == Scenario::EqualShadow ? "Q" : " "));
    CHECK(upper.acknowledgements.empty());
  });
  app.run(4, std::make_unique<AnsiRgbDriver>());
}

TEST_CASE("ScrollView keeps measured ANSI Exact placement through a local "
          "counter-move",
          "[scrollview][pixels][ansi-exact-counter-move]") {
  AnsiScrollSlot slot;
  auto& leaf = slot.leaf;
  leaf.art = tfsupport::solid(1, 2, Pixel{12, 34, 56, 255});
  leaf.placement.fit = PlacementFit::Exact;
  ScrollPixelApp app;
  const Rect before{1, 0, 2, 1};
  const Rect after{0, 0, 2, 1};
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, {0, 0, 3, 1}}}));
  const Screen* projected = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    projected = &screen;
    if (frame <= 1) {
      slot.region = frame == 0 ? before : after;
      app.outer.set_geometry({frame == 0 ? 2 : 3, 1, 3, 1});
    }
    app.outer.draw(screen);
    app.collect(app.outer);
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    REQUIRE(projected);
    check_ansi_raster(grid, 3);
    CHECK(projected->text_at(4, 1) == "Q");
    CHECK(grid.at(4, 1).text == "Q");
    CHECK(grid.at(2, 1).text == " ");
    CHECK(grid.at(5, 1).text == " ");
    CHECK(leaf.borrows ==
          std::vector<std::pair<Rect, Extent>>{{before, {2, 2}}});
    CHECK(leaf.encoded_borrows == std::vector<Rect>{before});
    CHECK(leaf.submissions ==
          std::vector<std::pair<Rect, std::uint64_t>>{{before, 7}});
    if (frame > 0) CHECK(wire.empty());
  });
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  app.run(4, std::move(driver));
  CHECK(app.errors.empty());
}

TEST_CASE(
    "ScrollView retains ordinary ANSI ownership across an unsupported crop",
    "[scrollview][pixels][ansi-crop-handoff]") {
  const bool refuse = GENERATE(false, true);
  constexpr Rect cell{2, 1, 1, 1};
  constexpr int a_color = 0x194271;
  constexpr int b_color = 0x1d89d3;
  AnsiCoverageLeaf a(tfsupport::solid(1, 2, Pixel{25, 66, 113, 255}));
  UnavailableAnsiLeaf b;
  AnsiCoverageLeaf c(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  a.set_geometry(cell);
  b.set_geometry(cell);
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, ansi_producer}}));
  const Screen* projected = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    projected = &screen;
    b.available = frame != 1;
    app.sink.refuse = refuse && frame == 3;
    screen.write_text(8, 1, frame < 3 ? "M" : "N", ansi_fg, ansi_bg);
    a.draw(screen);
    app.collect(a);
    if (frame < 6) {
      b.draw(screen);
      app.collect(b);
    }
    if (frame < 3) {
      app.outer.set_geometry(frame == 0 ? ansi_full : cell);
      app.outer.draw(screen);
      app.collect(app.outer);
    }
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const bool rejected = refuse && frame == 3;
    CAPTURE(frame, refuse);
    const auto& wire = coverage_frame(app, grid, observed, !rejected);
    if (frame == 0) {
      check_ansi_raster(grid, 2);
      check_ansi_raster(grid, 3);
    } else {
      const auto color = frame == 1 || frame == 6 ? a_color : b_color;
      check_ansi_raster(grid, 2, color);
      CHECK(grid.at(3, 1).text == " ");
      if (rejected) {
        auto attempted = grid;
        attempted.feed(wire);
        check_ansi_raster(attempted, 2, b_color);
        CHECK(attempted.at(8, 1).text == "N");
      }
    }
    CHECK(grid.at(8, 1).text == ((frame < 3 || rejected) ? "M" : "N"));
    REQUIRE(projected);
    CHECK(projected->text_at(2, 1) == ((frame == 1 || frame == 2) ? "Q" : ""));
    if (frame == 1) CHECK(wire.find('Q') != std::string::npos);
    if (frame == 2) CHECK(wire.find('Q') == std::string::npos);
    if (frame == 5) CHECK(wire.empty());
    CHECK(a.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{cell, 7}});
    CHECK(b.acknowledgements == 1);
    CHECK(c.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
  });
  app.run(7, std::make_unique<AnsiRgbDriver>());
  CHECK(std::ranges::count_if(app.errors, [](const ErrorEvent& error) {
          return error.severity == Severity::Warning &&
                 error.source == "sink" && error.message == "refused";
        }) == (refuse ? 1 : 0));
  CHECK(std::ranges::count_if(app.errors, [](const ErrorEvent& error) {
          return error.severity == Severity::Warning && error.source == "app" &&
                 error.message == "ScrollView pixel region: driver cannot "
                                  "honour the image placement";
        }) == 1);
}

namespace {

struct ExactHandoffLeaf final : Widget {
  Image art = tfsupport::solid(1, 2, Pixel{12, 34, 56, 255});
  PixelRegionState state{PixelRegionMode::Persistent, true, 7};
  bool available{true};
  std::vector<Rect> encoded_queries;
  std::vector<std::pair<Rect, Extent>> borrows;
  std::vector<std::pair<Rect, std::uint64_t>> acknowledgements;

  auto draw(Screen& screen) -> void override {
    for (int x = rect().x; x < rect().x + rect().w; ++x)
      screen.write_text(x, rect().y, "Q", ansi_fg, ansi_bg, ansi_style);
  }
  auto pixel_regions() -> std::vector<Rect> override { return {rect()}; }
  auto pixel_region_state(Rect) const noexcept -> PixelRegionState override {
    return state;
  }
  auto pixel_placement(Rect) const noexcept -> ImagePlacementOptions override {
    return {.fit = PlacementFit::Exact};
  }
  auto draw_encoded_pixels(Rect region) -> const EncodedImage* override {
    encoded_queries.push_back(region);
    return nullptr;
  }
  auto draw_pixels(Rect region, Extent preferred) -> const Image* override {
    borrows.emplace_back(region, preferred);
    return available ? &art : nullptr;
  }
  auto pixel_region_submitted(Rect region, std::uint64_t revision) noexcept
      -> void override {
    acknowledgements.emplace_back(region, revision);
    if (revision == state.content_revision) state.content_dirty = false;
  }

  auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
      -> void override {
    pixel_region_submitted(region, revision);
  }
};

struct ExactHandoffSlot final : Widget {
  ExactHandoffLeaf leaf;
  Rect region{};

  auto draw(Screen& screen) -> void override {
    leaf.set_geometry(region);
    leaf.draw(screen);
  }
  auto pixel_children() -> std::vector<Widget*> override { return {&leaf}; }
};

} // namespace

TEST_CASE("ScrollView records a validated ANSI Exact declaration with "
          "unchanged placement",
          "[scrollview][pixels][ansi-exact-declaration]") {
  constexpr Rect before{1, 0, 2, 1};
  constexpr Rect after{0, 0, 3, 1};
  ExactHandoffSlot slot;
  auto& leaf = slot.leaf;
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, {0, 0, 3, 1}}}));
  app.paint = [&](Screen& screen, int frame) {
    slot.region = frame == 0 ? before : after;
    app.outer.set_geometry({frame == 0 ? 2 : 3, 1, 3, 1});
    leaf.available = frame != 4;
    if (frame == 5 || frame == 7) {
      leaf.art =
          tfsupport::solid(frame == 5 ? 1 : 2, 2, Pixel{25, 66, 113, 255});
      leaf.state = {PixelRegionMode::Persistent, true,
                    static_cast<std::uint64_t>(frame == 5 ? 8 : 9)};
    }
    app.outer.draw(screen);
    app.collect(app.outer);
  };

  tfsupport::TerminalGrid grid(12, 8);
  using Borrow = std::pair<Rect, Extent>;
  using Acknowledgement = std::pair<Rect, std::uint64_t>;
  std::vector<Borrow> expected_borrows;
  std::vector<Rect> expected_queries;
  std::vector<Acknowledgement> expected_acknowledgements;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    check_ansi_raster(grid, 3, frame < 5 ? 0x0c2238 : 0x194271);
    if (frame >= 7)
      check_ansi_raster(grid, 4, 0x194271);
    else
      CHECK(grid.at(4, 1).text == "Q");
    CHECK(grid.at(5, 1).text == (frame == 0 ? " " : "Q"));
    if (frame == 0) {
      expected_borrows.emplace_back(before, Extent{2, 2});
      expected_queries.push_back(before);
      expected_acknowledgements.emplace_back(before, 7);
    }
    if (frame == 1 || frame == 5 || frame == 7) {
      expected_borrows.emplace_back(after, Extent{3, 2});
      expected_queries.push_back(after);
    }
    if (frame == 5 || frame == 7)
      expected_acknowledgements.emplace_back(after, frame == 5 ? 8 : 9);
    CHECK(leaf.borrows == expected_borrows);
    CHECK(leaf.encoded_queries == expected_queries);
    CHECK(leaf.acknowledgements == expected_acknowledgements);
    if (frame == 1) CHECK(wire.find(ansi_block) == std::string::npos);
    if ((frame >= 2 && frame <= 4) || frame == 6 || frame == 8)
      CHECK(wire.empty());
  });

  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  app.run(9, std::move(driver));
  CHECK(app.errors.empty());
}

TEST_CASE(
    "ScrollView repaints a same-size ANSI Exact raster at a new preference",
    "[scrollview][pixels][scrollview-resident-resize]") {
  const bool refuse = GENERATE(false, true);
  constexpr Rect before{1, 0, 2, 1};
  constexpr Rect after{0, 0, 3, 1};
  ExactHandoffSlot slot;
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&slot, {0, 0, 3, 1}}}));
  app.paint = [&](Screen& screen, int frame) {
    slot.region = frame == 0 ? before : after;
    app.outer.set_geometry({frame == 0 ? 2 : 3, 1, 3, 1});
    if (frame == 1)
      slot.leaf.art = tfsupport::solid(1, 2, Pixel{25, 66, 113, 255});
    app.sink.refuse = refuse && frame == 1;
    app.outer.draw(screen);
    app.collect(app.outer);
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const bool rejected = refuse && frame == 1;
    CAPTURE(frame, refuse);
    const auto& wire = coverage_frame(app, grid, observed, !rejected);
    check_ansi_raster(grid, 3, frame == 0 || rejected ? 0x0c2238 : 0x194271);
    if (rejected) {
      auto attempted = grid;
      attempted.feed(wire);
      check_ansi_raster(attempted, 3, 0x194271);
    }
    if (frame == 3) CHECK(wire.empty());
  });
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  app.run(4, std::move(driver));

  REQUIRE(slot.leaf.borrows.size() == (refuse ? 3u : 2u));
  CHECK(slot.leaf.borrows.front() == std::pair{before, Extent{2, 2}});
  CHECK(slot.leaf.borrows.back() == std::pair{after, Extent{3, 2}});
  CHECK(slot.leaf.acknowledgements ==
        std::vector<std::pair<Rect, std::uint64_t>>{{before, 7}});
  REQUIRE(app.errors.size() == (refuse ? 1u : 0u));
  if (refuse) CHECK(app.errors.front().source == "sink");
}

TEST_CASE("ScrollView reports each ordinary ANSI replay outage once",
          "[scrollview][pixels][ansi-replay-outage]") {
  const bool demand = GENERATE(false, true);
  constexpr Rect cell{2, 1, 1, 1};
  constexpr Rect slot{0, 0, 1, 1};
  AnsiCoverageLeaf a(tfsupport::solid(1, 2, Pixel{25, 66, 113, 255}));
  UnavailableAnsiLeaf b;
  AnsiCoverageLeaf c(tfsupport::solid(1, 2, Pixel{12, 34, 56, 255}));
  a.set_geometry(cell);
  b.set_geometry(cell);
  ScrollPixelApp app;
  if (demand) app.set_render_mode(RenderMode::Demand);
  app.outer.set_geometry(cell);
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, slot}}));
  app.paint = [&](Screen& screen, int frame) {
    b.available = frame == 0 || (!demand && (frame == 4 || frame >= 8));
    a.draw(screen);
    app.collect(a);
    b.draw(screen);
    app.collect(b);
    if (frame == 0 || (!demand && frame == 5)) {
      app.outer.draw(screen);
      app.collect(app.outer);
    }
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame, demand);
    const auto& wire = coverage_frame(app, grid, observed);
    if (frame == 0 || (!demand && frame == 5)) {
      check_ansi_raster(grid, 2);
    } else {
      check_ansi_raster(grid, 2, b.available ? 0x1d89d3 : 0x194271);
    }
    CHECK(a.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{cell, 7}});
    CHECK(b.acknowledgements == 1);
    const auto warnings =
        std::ranges::count_if(app.errors, [](const ErrorEvent& error) {
          return error.severity == Severity::Warning && error.source == "app" &&
                 error.message == "pixel region: ANSI repair payload changed";
        });
    CHECK(warnings == (frame < 2 ? 0 : frame >= 7 && !demand ? 2 : 1));
    if (frame == 2 || frame == 3 || (!demand && (frame == 7 || frame == 9)))
      CHECK(wire.empty());
    if (demand && frame == 0) app.request_render();
  });
  app.run(10, std::make_unique<AnsiRgbDriver>());
  CHECK(app.frame == (demand ? 3 : 10));
  CHECK(app.errors.size() == (demand ? 1u : 2u));
  CHECK(b.borrows == (demand ? 3 : 8));
}

TEST_CASE(
    "ScrollView tracks ordinary ANSI coverage arriving after an uncovered crop",
    "[scrollview][pixels][ansi-coverage-gap]") {
  enum class Arrival { Accepted, RefusedThenRetried, RefusedThenOmitted, None };
  const auto arrival = GENERATE(Arrival::Accepted, Arrival::RefusedThenRetried,
                                Arrival::RefusedThenOmitted, Arrival::None);
  constexpr Rect cell{2, 1, 1, 1};
  constexpr int b_color = 0x1d89d3;
  const bool reject = arrival == Arrival::RefusedThenRetried ||
                      arrival == Arrival::RefusedThenOmitted;
  const bool live_b =
      arrival == Arrival::Accepted || arrival == Arrival::RefusedThenRetried;
  AnsiCoverageLeaf b(tfsupport::solid(1, 2, Pixel{29, 137, 211, 255}));
  AnsiCoverageLeaf c(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  b.set_geometry(cell);
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, ansi_producer}}));
  const Screen* projected = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    projected = &screen;
    app.sink.refuse = reject && frame == 2;
    screen.write_text(8, 1, frame < 2 ? "M" : "N", ansi_fg, ansi_bg);
    if ((frame == 2 && arrival != Arrival::None) || (frame > 2 && live_b)) {
      b.draw(screen);
      app.collect(b);
    }
    if (frame < 4) {
      app.outer.set_geometry(frame == 0 ? ansi_full : cell);
      app.outer.draw(screen);
      app.collect(app.outer);
    }
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const bool refused = reject && frame == 2;
    const bool accepted_b = live_b && frame >= (reject ? 3 : 2);
    CAPTURE(frame, static_cast<int>(arrival), refused, accepted_b);
    REQUIRE(projected);
    const auto previous_grid = grid;
    const auto& wire = coverage_frame(app, grid, observed, !refused);
    if (frame == 0) {
      check_ansi_raster(grid, 2);
      check_ansi_raster(grid, 3);
    } else if (frame < 4) {
      CHECK(projected->text_at(2, 1) == "Q");
      check_ansi_blank(*projected, grid, 3);
      if (accepted_b) {
        check_ansi_raster(grid, 2, b_color);
      } else {
        check_ansi_authored(*projected, grid, 2, "Q");
      }
      if (refused) {
        auto attempted = grid;
        attempted.feed(wire);
        check_ansi_raster(attempted, 2, b_color);
        CHECK(attempted.at(8, 1).text == "N");
      }
    } else {
      CHECK(projected->at(2, 1).blank());
      if (live_b) {
        check_ansi_raster(grid, 2, b_color);
        if (frame == 4) {
          // The renderer still emits Q-to-blank damage. The clean raster
          // is borrowed again after that damage in the same accepted write.
          const auto raster = wire.find(ansi_block);
          CHECK(raster != std::string::npos);
          if (raster != std::string::npos) {
            auto before_replay = previous_grid;
            before_replay.feed(std::string_view(wire).substr(0, raster));
            CHECK(before_replay.at(2, 1).text == " ");
          }
        }
      } else {
        check_ansi_blank(*projected, grid, 2);
      }
    }
    CHECK(grid.at(8, 1).text == ((frame < 2 || refused) ? "M" : "N"));
    if (frame == 5) CHECK(wire.empty());
    CHECK(b.state.content_dirty == !accepted_b);
    CHECK(b.acknowledgements.size() == (accepted_b ? 1u : 0u));
    std::size_t borrows = frame >= 2 && arrival != Arrival::None ? 1u : 0u;
    if (frame >= 3 && arrival == Arrival::RefusedThenRetried) ++borrows;
    if (frame >= 4 && live_b) ++borrows;
    CHECK(b.borrows.size() == borrows);
    CHECK(c.borrows.size() == 1);
    CHECK(c.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
  });
  app.run(6, std::make_unique<AnsiRgbDriver>());
  using Submission = std::pair<Rect, std::uint64_t>;
  if (live_b) CHECK(b.acknowledgements == std::vector<Submission>{{cell, 7}});
  CHECK(app.errors.size() == (reject ? 2u : 1u));
  CHECK(std::ranges::count_if(app.errors, [](const ErrorEvent& error) {
          return error.severity == Severity::Warning && error.source == "app" &&
                 error.message == "ScrollView pixel region: driver cannot "
                                  "honour the image placement";
        }) == 1);
  CHECK(std::ranges::count_if(app.errors, [](const ErrorEvent& error) {
          return error.severity == Severity::Warning &&
                 error.source == "sink" && error.message == "refused";
        }) == (reject ? 1 : 0));
}

TEST_CASE(
    "ScrollView distinguishes unavailable ANSI replay from translucent updates",
    "[scrollview][pixels][ansi-viewport-failure-cause]") {
  constexpr Rect cell{2, 1, 1, 1};
  constexpr Rect slot{0, 0, 1, 1};
  ExactHandoffLeaf lower;
  AnsiCoverageLeaf upper(tfsupport::solid(1, 2, Pixel{29, 137, 211, 255}));
  ScrollPixelApp app;
  ScrollView lower_view;
  lower_view.set_geometry(cell);
  app.outer.set_geometry(cell);
  REQUIRE(lower_view.set_items(std::array{ScrollViewItem{&lower, slot}}));
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&upper, slot}}));
  const Screen* projected = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    projected = &screen;
    lower.available = frame == 0 || frame >= 3;
    if (frame == 3 || frame == 7) {
      lower.art = tfsupport::solid(1, 2, Pixel{12, 34, 56, 127});
      lower.state.content_dirty = true;
      ++lower.state.content_revision;
    } else if (frame == 5) {
      lower.art = tfsupport::solid(1, 2, Pixel{12, 34, 56, 255});
      lower.state.content_dirty = true;
      ++lower.state.content_revision;
    }
    lower_view.draw(screen);
    app.collect(lower_view);
    if (frame == 0) {
      app.outer.draw(screen);
      app.collect(app.outer);
    }
  };

  const auto warnings = [&](std::string_view source, std::string_view message) {
    return std::ranges::count_if(app.errors, [&](const ErrorEvent& error) {
      return error.severity == Severity::Warning && error.source == source &&
             error.message == message;
    });
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    REQUIRE(projected);
    if (frame == 0) {
      check_ansi_raster(grid, 2, 0x1d89d3);
    } else if (frame == 5 || frame == 6) {
      check_ansi_raster(grid, 2);
      if (frame == 6) CHECK(wire.empty());
    } else {
      check_ansi_authored(*projected, grid, 2, "Q");
      CHECK(wire.find(ansi_block) == std::string::npos);
    }
    using Submission = std::pair<Rect, std::uint64_t>;
    auto acknowledgements = std::vector<Submission>{{slot, 7}};
    if (frame >= 5) acknowledgements.emplace_back(slot, 9);
    CHECK(lower.acknowledgements == acknowledgements);
    CHECK(lower.state.content_dirty ==
          (frame == 3 || frame == 4 || frame >= 7));
    CHECK(lower.borrows.size() ==
          static_cast<std::size_t>(frame < 6 ? frame + 1 : frame));
    // An ErrorEvent queued during drawing is delivered on the next frame.
    CHECK(warnings(
              "app",
              "ScrollView pixel region: ANSI repair payload is unavailable") ==
          (frame >= 2 ? 1 : 0));
    CHECK(
        warnings("ansi_rgb", "draw_image: ansi_rgb refuses translucent RGBA") ==
        (frame >= 8   ? 2
         : frame >= 4 ? 1
                      : 0));
    CHECK(upper.acknowledgements == std::vector<Submission>{{slot, 7}});
  });
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  app.run(10, std::move(driver));
  REQUIRE(app.errors.size() >= 2);
  CHECK(app.errors[0].source == "app");
  CHECK(app.errors[1].source == "ansi_rgb");
  CHECK(app.errors.size() == 3);
}

namespace {

constexpr std::string_view placement_refusal =
    "ScrollView pixel region: driver cannot honour the image placement";
constexpr std::string_view geometry_refusal =
    "ScrollView pixel region: Exact coverage requires measured driver cell "
    "geometry";

enum class CropExit { Viewport, Ordinary, NoWriter };
enum class CropPath { Move, Stationary, RefusedMove, Unmeasured };

auto check_crop_warnings(const ScrollPixelApp& app, std::string_view expected)
    -> void {
  std::string actual;
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    if (error.source == "app" && error.message == placement_refusal)
      actual += 'P';
    else if (error.source == "app" && error.message == geometry_refusal)
      actual += 'G';
    else if (error.source == "sink" && error.message == "refused")
      actual += 'S';
    else {
      CAPTURE(error.source, error.message);
      FAIL_CHECK("unexpected warning");
    }
  }
  CHECK(actual == expected);
}

// Each pair describes the physical cells at (2,1) and (3,1) at the write
// boundary. B is an accepted raster, C the original raster, Q authored text,
// and '.' a blank. The rejected move leaves B and the sentinel at their prior
// accepted positions, while the attempted bytes would show the moved raster.
auto check_crop_display(const tfsupport::TerminalGrid& grid,
                        std::string_view pair, char sentinel) -> void {
  REQUIRE(pair.size() == 2);
  std::array<std::string_view, 12> cells;
  cells.fill(" ");
  for (int i = 0; i < 2; ++i) {
    const int x = i + 2;
    switch (pair[i]) {
      case 'C':
        check_ansi_raster(grid, x);
        cells[x] = ansi_block;
        break;
      case 'B':
        check_ansi_raster(grid, x, 0x1d89d3);
        cells[x] = ansi_block;
        break;
      case 'Q': {
        const auto& q = grid.at(x, 1);
        CHECK(q.fg == 0x0d578e);
        CHECK(q.bg == 0x291663);
        CHECK(q.attrs == ansi_style);
        cells[x] = "Q";
        break;
      }
      case '.': CHECK(grid.at(x, 1).text == " "); break;
    }
  }
  cells[8] = {&sentinel, 1};
  std::string row;
  for (auto cell : cells)
    row += cell;
  CHECK(grid.row_text(1) == row);
  for (int y = 0; y < 8; ++y)
    if (y != 1) CHECK(grid.row_text(y) == std::string(12, ' '));
}

auto check_crop_exit(CropPath path, CropExit exit,
                     const std::array<std::string_view, 7>& display) -> void {
  const bool no_writer = exit == CropExit::NoWriter;
  const bool moved = path == CropPath::Move || path == CropPath::RefusedMove;
  const bool refuse = path == CropPath::RefusedMove;
  const bool exact = path == CropPath::Unmeasured;
  const Rect left{2, 1, 1, 1};
  const Rect target{moved ? 3 : 2, 1, 1, 1};
  constexpr Rect one_cell_slot{0, 0, 1, 1};
  AnsiCoverageLeaf b(tfsupport::solid(1, 2, Pixel{29, 137, 211, 255}));
  AnsiCoverageLeaf c(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  if (exact) c.placement.fit = PlacementFit::Exact;
  ScrollPixelApp app;
  auto driver = std::make_unique<AnsiRgbDriver>();
  REQUIRE(driver->supports_image_placement(c.placement));
  auto crop = c.placement;
  crop.source = PixelRect{0, 0, 1, 1};
  REQUIRE_FALSE(driver->supports_image_placement(crop));
  REQUIRE_FALSE(driver->reported_cell_pixel_size());
  auto& ansi = *driver;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, ansi_producer}}));
  const Screen* screen_after_draw = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    screen_after_draw = &screen;
    app.sink.refuse = refuse && frame == 3;
    screen.write_text(8, 1, frame < 3 || !refuse ? "M" : "N", ansi_fg, ansi_bg);
    if (frame == 1) {
      c.state.content_dirty = true;
      c.state.content_revision = 9;
      if (exact)
        REQUIRE(
            app.outer.set_items(std::array{ScrollViewItem{&c, one_cell_slot}}));
    }
    if (exact) {
      ansi.set_cell_pixel_size(frame == 0 ? Extent{1, 2} : Extent{});
      CHECK(ansi.reported_cell_pixel_size().has_value() == (frame == 0));
    }
    if (!no_writer && frame >= 2 && (frame < 5 || exit != CropExit::Ordinary)) {
      if (app.sink.refuse) {
        b.state.content_dirty = true;
        b.state.content_revision = 9;
      }
      b.set_geometry(frame == 2 ? left : target);
      b.draw(screen);
      app.collect(b);
    }
    if (frame < 5 || exit == CropExit::Ordinary) {
      app.outer.set_geometry(frame == 0  ? ansi_full
                             : frame < 3 ? left
                                         : target);
      app.outer.draw(screen);
      CHECK(c.rect() == (exact && frame > 0 ? one_cell_slot : ansi_producer));
      app.collect(app.outer);
    }
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const bool rejected = refuse && frame == 3;
    CAPTURE(frame, display[frame]);
    const auto& wire = coverage_frame(app, grid, observed, !rejected);
    check_crop_display(grid, display[frame], refuse && frame >= 4 ? 'N' : 'M');
    if (rejected) {
      auto attempted = grid;
      attempted.feed(wire);
      check_crop_display(attempted, ".B", 'N');
    }
    REQUIRE(screen_after_draw);
    if (frame > 0 && (frame < 5 || exit == CropExit::Ordinary)) {
      const int x = frame < 3 ? left.x : target.x;
      CHECK(screen_after_draw->text_at(x, 1) == "Q");
    }
    if (frame == 4 && !refuse) CHECK(wire.empty());
    if (frame == 5) {
      // A clean B must survive Q-to-blank damage. With B omitted, Q
      // replaces the old raster directly. Damage stays at the affected cell.
      const auto raster = wire.find(ansi_block);
      if (exit == CropExit::Viewport) {
        CHECK(raster != std::string::npos);
        if (raster != std::string::npos)
          CHECK(wire.find(ansi_block, raster + ansi_block.size()) ==
                std::string::npos);
      } else {
        CHECK(raster == std::string::npos);
      }
      CHECK(wire.find_first_of("MN") == std::string::npos);
    }
    if (frame == 6) CHECK(wire.empty());
    using Submission = std::pair<Rect, std::uint64_t>;
    auto accepted_b = std::vector<Submission>{};
    if (!no_writer && frame >= 2) accepted_b.emplace_back(left, 7);
    if (refuse && frame >= 4) accepted_b.emplace_back(target, 9);
    CHECK(b.acknowledgements == accepted_b);
    CHECK(b.state.content_dirty == (no_writer || frame < 2 || rejected));
    CHECK(c.borrows.size() == 1);
    CHECK(c.acknowledgements == std::vector<Submission>{{ansi_producer, 7}});
    CHECK(c.state.content_dirty == (frame > 0));
    // Drawing warnings are dispatched at the start of the next frame.
    check_crop_warnings(app, frame < 2              ? ""
                             : exact                ? "G"
                             : refuse && frame >= 4 ? "PS"
                                                    : "P");
  });
  app.run(static_cast<int>(display.size()), std::move(driver));
}

} // namespace

TEST_CASE("ScrollView moving refused crop preserves the clean ordinary writer",
          "[scrollview][pixels][ansi-move-omit-viewport]") {
  check_crop_exit(CropPath::Move, CropExit::Viewport,
                  {"CC", "Q.", "B.", ".B", ".B", ".B", ".B"});
}

TEST_CASE("ScrollView moving refused crop exposes fallback when the ordinary "
          "writer exits",
          "[scrollview][pixels][ansi-move-omit-ordinary]") {
  check_crop_exit(CropPath::Move, CropExit::Ordinary,
                  {"CC", "Q.", "B.", ".B", ".B", ".Q", ".Q"});
}

TEST_CASE(
    "ScrollView stationary refused crop converges after either writer exits",
    "[scrollview][pixels][ansi-move-stationary]") {
  SECTION("omit viewport") {
    check_crop_exit(CropPath::Stationary, CropExit::Viewport,
                    {"CC", "Q.", "B.", "B.", "B.", "B.", "B."});
  }
  SECTION("omit ordinary") {
    check_crop_exit(CropPath::Stationary, CropExit::Ordinary,
                    {"CC", "Q.", "B.", "B.", "B.", "Q.", "Q."});
  }
}

TEST_CASE("ScrollView moves a refused crop with no ordinary writer",
          "[scrollview][pixels][ansi-move-no-writer]") {
  check_crop_exit(CropPath::Move, CropExit::NoWriter,
                  {"CC", "Q.", "Q.", ".Q", ".Q", "..", ".."});
}

TEST_CASE("ScrollView retries movement after refusing the entire ANSI write",
          "[scrollview][pixels][ansi-move-retry]") {
  SECTION("omit viewport after successful retry") {
    check_crop_exit(CropPath::RefusedMove, CropExit::Viewport,
                    {"CC", "Q.", "B.", "B.", ".B", ".B", ".B"});
  }
  SECTION("omit ordinary after successful retry") {
    check_crop_exit(CropPath::RefusedMove, CropExit::Ordinary,
                    {"CC", "Q.", "B.", "B.", ".B", ".Q", ".Q"});
  }
}

TEST_CASE("ScrollView unmeasured Exact fallback survives either writer exiting",
          "[scrollview][pixels][ansi-move-unmeasured]") {
  SECTION("omit viewport") {
    check_crop_exit(CropPath::Unmeasured, CropExit::Viewport,
                    {"CC", "Q.", "B.", "B.", "B.", "B.", "B."});
  }
  SECTION("omit ordinary") {
    check_crop_exit(CropPath::Unmeasured, CropExit::Ordinary,
                    {"CC", "Q.", "B.", "B.", "B.", "Q.", "Q."});
  }
}

TEST_CASE(
    "ScrollView warns when Exact refusal changes between crop and geometry",
    "[scrollview][pixels][ansi-crop-warning-transition]") {
  struct Step {
    int width;
    bool measured;
    std::string_view display;
    std::string_view warnings;
  };
  constexpr std::array steps{
      Step{1, false, "Q.", ""},    Step{1, false, "Q.", "P"},
      Step{2, false, "QQ", "P"},   Step{2, false, "QQ", "PG"},
      Step{2, true, "CC", "PG"},   Step{2, true, "CC", "PG"},
      Step{2, false, "QQ", "PG"},  Step{2, false, "QQ", "PGG"},
      Step{1, false, "Q.", "PGG"}, Step{1, false, "Q.", "PGGP"},
  };
  AnsiCoverageLeaf c(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  c.placement.fit = PlacementFit::Exact;
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, ansi_producer}}));
  auto driver = std::make_unique<AnsiRgbDriver>();
  REQUIRE_FALSE(driver->reported_cell_pixel_size());
  REQUIRE(driver->supports_image_placement(c.placement));
  auto crop = c.placement;
  crop.source = PixelRect{0, 0, 1, 1};
  REQUIRE_FALSE(driver->supports_image_placement(crop));
  auto& ansi = *driver;
  app.paint = [&](Screen& screen, int frame) {
    const auto& step = steps[frame];
    screen.write_text(8, 1, "M", ansi_fg, ansi_bg);
    ansi.set_cell_pixel_size(step.measured ? Extent{1, 2} : Extent{});
    CHECK(ansi.reported_cell_pixel_size().has_value() == step.measured);
    if (frame == 6) {
      c.state.content_dirty = true;
      c.state.content_revision = 9;
    }
    app.outer.set_geometry({2, 1, step.width, 1});
    app.outer.draw(screen);
    REQUIRE(c.rect() == ansi_producer);
    app.collect(app.outer);
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& step = steps[frame];
    const auto& wire = coverage_frame(app, grid, observed);
    check_crop_display(grid, step.display, 'M');
    check_crop_warnings(app, step.warnings);
    CHECK(c.state.content_dirty == !step.measured);
    CHECK(c.borrows.size() == (frame >= 4 ? 1u : 0u));
    using Submission = std::pair<Rect, std::uint64_t>;
    auto submissions = std::vector<Submission>{};
    if (frame >= 4) submissions.emplace_back(ansi_producer, 7);
    CHECK(c.acknowledgements == submissions);
    if (frame % 2 == 1) CHECK(wire.empty());
  });
  app.run(static_cast<int>(steps.size()), std::move(driver));
}

namespace {

enum CoverageControlFlag {
  Quiet = 1 << 0,
  Unavailable = 1 << 1,
  Damage = 1 << 2,
  Reject = 1 << 3,
  DirtyB = 1 << 4,
  DirtyC = 1 << 5,
  ReviseB = 1 << 6,
  Png = 1 << 7,
  NoRaster = 1 << 8,
};

struct CoverageControlStep {
  int cx;
  int cw;
  int bx;
  std::string_view visible;
  std::string_view warnings;
  int b_acks;
  std::size_t c_acks;
  int flags{0};
  int b_borrows{-1};
  std::string_view attempted{};
};

auto check_coverage_control_warnings(const ScrollPixelApp& app,
                                     std::string_view expected) -> void {
  std::string actual;
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    CAPTURE(error.source, error.message);
    if (error.source == "app" && error.message == placement_refusal)
      actual += 'P';
    else if (error.source == "app" &&
             error.message == "ScrollView pixel region: crop boundary splits a "
                              "wide cell glyph")
      actual += 'W';
    else if (error.source == "app" &&
             error.message == "pixel region: encoded image format is "
                              "unsupported; using the widget's cell Baseline")
      actual += 'F';
    else if (error.source == "app" &&
             error.message == "pixel region: ANSI repair payload changed")
      actual += 'R';
    else if (error.source == "sink" && error.message == "refused")
      actual += 'S';
    else
      FAIL_CHECK("unexpected diagnostic");
  }
  CHECK(actual == expected);
}

auto check_coverage_control_grid(const tfsupport::TerminalGrid& grid,
                                 std::string_view expected, char sentinel)
    -> void {
  REQUIRE(expected.size() == 4);
  CAPTURE(grid.row_text(1), expected);
  std::string row(2, ' ');
  for (int x = 2; const char cell : expected) {
    if (cell == 'B' || cell == 'C') {
      check_ansi_raster(grid, x, cell == 'B' ? 0x1d89d3 : 0x0c2238);
      row += ansi_block;
    } else {
      row += cell == '.' ? ' ' : cell;
    }
    ++x;
  }
  row += "  ";
  row += sentinel;
  row += "   ";
  CHECK(grid.row_text(1) == row);
  for (int y = 0; y < 8; ++y)
    if (y != 1) CHECK(grid.row_text(y) == std::string(12, ' '));
}

auto check_coverage_control(std::span<const CoverageControlStep> steps,
                            int c_width, bool c_first) -> void {
  UnavailableAnsiLeaf b;
  ScrollPixelApp app;
  auto& c = app.plate;
  c.art = tfsupport::solid(c_width, 2, Pixel{12, 34, 56, 255});
  c.opaque_art.pixels = {c_width, 2};
  const Rect slot{0, 0, c_width, 1};
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, slot}}));
  auto driver = std::make_unique<AnsiRgbDriver>();
  REQUIRE(driver->supports_image_placement(c.placement));
  REQUIRE_FALSE(driver->supports_image_format(ImageFormat::Png));
  int before_borrows = 0;
  char accepted_sentinel = 'M';
  bool switch_sentinel = false;
  app.paint = [&](Screen& screen, int frame) {
    const auto& step = steps[frame];
    app.sink.refuse = (step.flags & Reject) != 0;
    switch_sentinel |= app.sink.refuse;
    screen.write_text(8, 1, switch_sentinel ? "N" : "M", ansi_fg, ansi_bg);
    before_borrows = b.borrows;
    b.available = (step.flags & Unavailable) == 0;
    if (step.flags & ReviseB) {
      b.state.content_dirty = true;
      ++b.state.content_revision;
    }
    if ((step.flags & Png) && !c.opaque) {
      c.opaque = true;
      c.state.content_dirty = true;
      ++c.state.content_revision;
    }
    const auto draw_b = [&] {
      if (step.bx == 0) return;
      b.set_geometry({step.bx, 1, 1, 1});
      b.draw(screen);
      app.collect(b);
    };
    const auto draw_c = [&] {
      if (step.cw == 0) return;
      app.outer.set_geometry({step.cx, 1, step.cw, 1});
      app.outer.draw(screen);
      REQUIRE(c.rect() == slot);
      app.collect(app.outer);
    };
    if (c_first) {
      draw_c();
      draw_b();
    } else {
      draw_b();
      draw_c();
    }
    if (step.flags & Damage)
      screen.write_text(step.bx, 1, "Q", ansi_fg, ansi_bg, ansi_style);
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const auto& step = steps[frame];
    CAPTURE(frame, c_first, step.visible);
    const bool accepted = (step.flags & Reject) == 0;
    const auto& wire = coverage_frame(app, grid, observed, accepted);
    CHECK(observed.bytes.cells == wire.size());
    if (accepted && switch_sentinel) accepted_sentinel = 'N';
    check_coverage_control_grid(grid, step.visible, accepted_sentinel);
    if (!accepted) {
      auto attempted = grid;
      attempted.feed(wire);
      check_coverage_control_grid(attempted, step.attempted, 'N');
    }
    if (step.flags & Quiet) CHECK(wire.empty());
    if (step.flags & NoRaster)
      CHECK(wire.find(ansi_block) == std::string::npos);
    if (step.b_borrows >= 0)
      CHECK(b.borrows - before_borrows == step.b_borrows);
    CHECK(b.acknowledgements == step.b_acks);
    CHECK(b.state.content_dirty == ((step.flags & DirtyB) != 0));
    CHECK(c.submissions.size() == step.c_acks);
    CHECK(c.state.content_dirty == ((step.flags & DirtyC) != 0));
    for (const auto& submission : c.submissions)
      CHECK(submission == std::pair{slot, std::uint64_t{7}});
    if (step.flags & Png) {
      CHECK(c.borrows.size() == 1);
      CHECK(c.encoded_borrows.size() == static_cast<std::size_t>(frame + 1));
    }
    check_coverage_control_warnings(app, step.warnings);
  });
  app.run(static_cast<int>(steps.size()), std::move(driver));
}

} // namespace

TEST_CASE("Refused ScrollView crop enters an undamaged unavailable ANSI raster",
          "[scrollview][pixels][ansi-cover-undamaged-unavailable]") {
  constexpr std::array steps{
      CoverageControlStep{2, 2, 0, "CC..", "", 0, 1, DirtyB},
      CoverageControlStep{2, 1, 0, "Q...", "", 0, 1, DirtyB},
      CoverageControlStep{2, 1, 3, "QB..", "P", 1, 1, 0, 1},
      CoverageControlStep{3, 1, 3, ".B..", "P", 1, 1, Unavailable | NoRaster,
                          0},
      CoverageControlStep{3, 1, 3, ".B..", "P", 1, 1, Unavailable | Quiet, 0},
      CoverageControlStep{0, 0, 3, ".B..", "P", 1, 1, Unavailable | Quiet, 0},
  };
  check_coverage_control(steps, 2, true);
}

TEST_CASE("Refused ScrollView crop enters an undamaged available ANSI raster",
          "[scrollview][pixels][ansi-cover-undamaged-available]") {
  constexpr std::array steps{
      CoverageControlStep{2, 2, 0, "CC..", "", 0, 1, DirtyB},
      CoverageControlStep{2, 1, 0, "Q...", "", 0, 1, DirtyB},
      CoverageControlStep{2, 1, 3, "QB..", "P", 1, 1, 0, 1},
      CoverageControlStep{3, 1, 3, ".B..", "P", 1, 1, NoRaster, 0},
      CoverageControlStep{3, 1, 3, ".B..", "P", 1, 1, Quiet, 0},
      CoverageControlStep{3, 1, 0, ".Q..", "P", 1, 1},
      CoverageControlStep{3, 1, 0, ".Q..", "P", 1, 1, Quiet},
  };
  check_coverage_control(steps, 2, true);
}

TEST_CASE("Actual cell damage requires a borrow to restore the ANSI raster",
          "[scrollview][pixels][ansi-cover-damaged]") {
  const bool available = GENERATE(false, true);
  const std::array steps{
      CoverageControlStep{2, 2, 0, "CC..", "", 0, 1, DirtyB},
      CoverageControlStep{2, 1, 0, "Q...", "", 0, 1, DirtyB},
      CoverageControlStep{2, 1, 3, "QB..", "P", 1, 1, 0, 1},
      CoverageControlStep{3, 1, 3, available ? ".B.." : ".Q..", "P", 1, 1,
                          Damage | (available ? 0 : Unavailable), 1},
      CoverageControlStep{
          3, 1, 3, available ? ".B.." : ".Q..", available ? "P" : "PR", 1, 1,
          Damage | Quiet | (available ? 0 : Unavailable), available ? 0 : 1},
  };
  check_coverage_control(steps, 2, true);
}

TEST_CASE(
    "A partly new refused crop preserves a clean ANSI raster through damage",
    "[scrollview][pixels][ansi-cover-partial]") {
  const bool c_first = GENERATE(false, true);
  const std::array steps{
      CoverageControlStep{2, 3, 5, "CCCB", "", 1, 1, 0, 1},
      CoverageControlStep{4, 2, 5, "..QB", "", 1, 1, 0, c_first ? 0 : 1},
      CoverageControlStep{4, 2, 5, "..QB", "P", 1, 1, Quiet, 0},
      CoverageControlStep{0, 0, 5, "...B", "P", 1, 1, 0, c_first ? 0 : 1},
      CoverageControlStep{0, 0, 5, "...B", "P", 1, 1, Quiet, 0},
  };
  check_coverage_control(steps, 3, c_first);
}

TEST_CASE(
    "A wholly new refused crop preserves a clean ANSI raster through damage",
    "[scrollview][pixels][ansi-cover-disjoint]") {
  const bool c_first = GENERATE(false, true);
  const std::array steps{
      CoverageControlStep{2, 2, 4, "CCB.", "", 1, 1, 0, 1},
      CoverageControlStep{4, 1, 4, "..B.", "", 1, 1, 0, c_first ? 0 : 1},
      CoverageControlStep{4, 1, 4, "..B.", "P", 1, 1, Quiet, 0},
      CoverageControlStep{4, 1, 0, "..Q.", "P", 1, 1},
      CoverageControlStep{4, 1, 0, "..Q.", "P", 1, 1, Quiet},
  };
  check_coverage_control(steps, 2, c_first);
}

TEST_CASE("Moved ANSI raster and fallback survive a refused frame outside the "
          "old crop",
          "[scrollview][pixels][ansi-cover-move-retry]") {
  const bool c_first = GENERATE(false, true);
  const bool omit_c = GENERATE(false, true);
  const std::string_view initial = c_first ? "BC.." : "CC..";
  const std::string_view after_omit = omit_c ? "..B." : "..Q.";
  const std::array steps{
      CoverageControlStep{2, 2, 2, initial, "", 1, 1, 0, 1},
      CoverageControlStep{4, 1, 4, initial, "", 1, 1, Reject | ReviseB | DirtyB,
                          1, "..B."},
      CoverageControlStep{4, 1, 4, "..B.", "PS", 2, 1, 0, 1},
      CoverageControlStep{4, 1, 4, "..B.", "PS", 2, 1, Quiet, 0},
      CoverageControlStep{omit_c ? 0 : 4, omit_c ? 0 : 1, omit_c ? 4 : 0,
                          after_omit, "PS", 2, 1},
      CoverageControlStep{omit_c ? 0 : 4, omit_c ? 0 : 1, omit_c ? 4 : 0,
                          after_omit, "PS", 2, 1, Quiet, 0},
  };
  check_coverage_control(steps, 2, c_first);
}

TEST_CASE("A first-frame crop refusal composes with a persistent ANSI raster",
          "[scrollview][pixels][ansi-cover-initial]") {
  const bool c_first = GENERATE(false, true);
  const std::array steps{
      CoverageControlStep{0, 0, 4, "..B.", "", 1, 0, DirtyC, 1},
      CoverageControlStep{4, 1, 4, "..B.", "", 1, 0, DirtyC, c_first ? 0 : 1},
      CoverageControlStep{4, 1, 4, "..B.", "P", 1, 0, DirtyC | Quiet, 0},
      CoverageControlStep{4, 1, 0, "..Q.", "P", 1, 0, DirtyC},
      CoverageControlStep{4, 1, 0, "..Q.", "P", 1, 0, DirtyC | Quiet},
  };
  check_coverage_control(steps, 2, c_first);
}

TEST_CASE(
    "Unsupported encoded replacement preserves fallback under an ANSI raster",
    "[scrollview][pixels][ansi-cover-encoded]") {
  const bool c_first = GENERATE(false, true);
  constexpr std::array steps{
      CoverageControlStep{2, 2, 0, "CC..", "", 0, 1, DirtyB},
      CoverageControlStep{2, 2, 0, "QQ..", "", 0, 1, Png | DirtyC | DirtyB},
      CoverageControlStep{2, 2, 2, "BQ..", "F", 1, 1, Png | DirtyC, 1},
      CoverageControlStep{2, 2, 2, "BQ..", "F", 1, 1, Png | DirtyC | Quiet, 0},
      CoverageControlStep{2, 2, 0, "QQ..", "F", 1, 1, Png | DirtyC},
      CoverageControlStep{2, 2, 0, "QQ..", "F", 1, 1, Png | DirtyC | Quiet},
  };
  check_coverage_control(steps, 2, c_first);
}

TEST_CASE(
    "Measured Exact reports placement and wide glyph refusals independently",
    "[scrollview][pixels][ansi-cover-exact-wide]") {
  struct Step {
    int width;
    bool wide;
    std::string_view diagnostics;
  };
  constexpr std::array steps{
      Step{1, false, ""},   Step{1, false, "P"},   Step{2, true, "P"},
      Step{2, true, "PW"},  Step{1, false, "PW"},  Step{1, false, "PWP"},
      Step{2, true, "PWP"}, Step{2, true, "PWPW"},
  };
  AnsiCoverageLeaf c(tfsupport::solid(1, 2, Pixel{12, 34, 56, 255}));
  c.placement.fit = PlacementFit::Exact;
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, ansi_producer}}));
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  REQUIRE(driver->reported_cell_pixel_size() == Extent{1, 2});
  REQUIRE(driver->supports_image_placement(c.placement));
  app.paint = [&](Screen& screen, int frame) {
    const auto& step = steps[frame];
    app.outer.set_geometry({2, 1, step.width, 1});
    app.outer.draw(screen);
    if (step.wide)
      screen.write_text(2, 1, coverage_wide, ansi_fg, ansi_bg, ansi_style);
    app.collect(app.outer);
    if (step.wide) {
      CHECK(screen.text_at(2, 1) == coverage_wide);
      CHECK(screen.text_at(3, 1) == std::string_view("\0", 1));
    }
  };

  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const auto& step = steps[frame];
    CAPTURE(frame);
    const auto& wire = wide_coverage_frame(app, grid, observed);
    CHECK(grid.row_text(1) == (step.wide ? "  []        " : "  Q         "));
    for (int y = 0; y < 8; ++y)
      if (y != 1) CHECK(grid.row_text(y) == std::string(12, ' '));
    CHECK(grid.at(2, 1).attrs == ansi_style);
    if (step.wide) CHECK(grid.at(3, 1).attrs == ansi_style);
    CHECK(c.acknowledgements.empty());
    CHECK(c.state.content_dirty);
    CHECK(c.borrows.size() ==
          static_cast<std::size_t>((frame / 4) * 2 +
                                   (step.wide ? frame % 4 - 1 : 0)));
    if (frame % 2 == 1) CHECK(wire.empty());
    check_coverage_control_warnings(app, step.diagnostics);
  });
  app.run(static_cast<int>(steps.size()), std::move(driver));
}

namespace {

struct AnsiFrameStep {
  std::string_view visible;
  int ordinary_borrows;
  bool translucent{false};
  bool late_text{false};
  bool unavailable{false};
  std::string_view attempted{};
};

auto check_ansi_frame_order(std::span<const AnsiFrameStep> steps, bool c_first)
    -> void {
  ScrollPixelApp app;
  UnavailableAnsiLeaf b;
  AnsiCoverageLeaf c(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  b.set_geometry({2, 1, 1, 1});
  app.outer.set_geometry(ansi_full);
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, ansi_producer}}));
  app.paint = [&](Screen& screen, int frame) {
    const auto& step = steps[frame];
    app.sink.refuse = !step.attempted.empty();
    b.available = !step.unavailable;
    if (step.translucent) c.state = {PixelRegionMode::Persistent, true, 8};
    screen.write_text(8, 1, "M", ansi_fg, ansi_bg);
    const auto draw_b = [&] {
      b.draw(screen);
      app.collect(b);
    };
    const auto draw_c = [&] {
      app.outer.draw(screen);
      app.collect(app.outer);
    };
    if (c_first) {
      draw_c();
      draw_b();
    } else {
      draw_b();
      draw_c();
    }
    if (step.late_text) screen.write_text(2, 1, "S", ansi_fg, ansi_bg);
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const auto& step = steps[frame];
    CAPTURE(frame, c_first);
    const bool accepted = step.attempted.empty();
    const auto& wire = coverage_frame(app, grid, observed, accepted);
    check_coverage_control_grid(grid, step.visible, 'M');
    if (!accepted) {
      auto attempted = grid;
      attempted.feed(wire);
      check_coverage_control_grid(attempted, step.attempted, 'M');
    }
    if (frame == 0 && step.late_text)
      CHECK(wire.find('S') != std::string::npos);
    if (frame > 0 && !step.translucent) CHECK(wire.empty());
    if (step.translucent && step.ordinary_borrows == 1)
      CHECK(wire.find(ansi_block) == std::string::npos);
    CHECK(b.borrows == step.ordinary_borrows);
    CHECK(b.acknowledgements == 1);
    CHECK_FALSE(b.state.content_dirty);
    CHECK(c.borrows.size() ==
          static_cast<std::size_t>(step.translucent ? frame + 1 : 1));
    CHECK(c.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{ansi_producer, 7}});
    CHECK(c.state.content_dirty == step.translucent);
  });
  app.run(static_cast<int>(steps.size()), std::make_unique<AnsiRgbDriver>());
}

enum class AnsiFrameRefusal {
  ImmediateCrop,
  Empty,
  Invalid,
  Wide,
  Translucent
};

auto check_ansi_frame_omission(AnsiFrameRefusal reason,
                               std::string_view initial,
                               std::string_view restored,
                               std::string_view diagnostic) -> void {
  ScrollPixelApp app;
  auto& c = app.plate;
  const bool wide = reason == AnsiFrameRefusal::Wide;
  AnsiCoverageLeaf b(
      tfsupport::solid(wide ? 2 : 1, 2, Pixel{29, 137, 211, 255}));
  b.set_geometry(wide ? ansi_full : Rect{2, 1, 1, 1});
  const bool clipped = reason == AnsiFrameRefusal::ImmediateCrop;
  const bool translucent = reason == AnsiFrameRefusal::Translucent;
  const int source_width = wide ? 1 : 2;
  c.art = reason == AnsiFrameRefusal::Empty
              ? Image{}
              : tfsupport::solid(
                    source_width, 2,
                    Pixel{12, 34, 56,
                          static_cast<std::uint8_t>(translucent ? 127 : 255)});
  if (clipped) c.state.mode = PixelRegionMode::Immediate;
  if (wide) c.placement.fit = PlacementFit::Exact;
  if (reason == AnsiFrameRefusal::Invalid) {
    c.opaque = true;
    c.opaque_art = {ImageFormat::Rgba32, c.opaque_bytes, {2, 2}};
  }
  app.outer.set_geometry(clipped ? Rect{2, 1, 1, 1} : ansi_full);
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, ansi_producer}}));
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  REQUIRE(driver->reported_cell_pixel_size() == Extent{1, 2});
  REQUIRE(driver->supports_image_placement(c.placement));
  REQUIRE(driver->supports_image_format(ImageFormat::Rgba32));

  app.paint = [&](Screen& screen, int frame) {
    if (frame == 0) {
      b.draw(screen);
      app.collect(b);
    }
    app.outer.draw(screen);
    if (wide)
      screen.write_text(2, 1, coverage_wide, ansi_fg, ansi_bg, ansi_style);
    app.collect(app.outer);
    if (translucent) screen.clear();
    screen.write_text(8, 1, "M", ansi_fg, ansi_bg);
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame, reason);
    const auto& wire = wide ? wide_coverage_frame(app, grid, observed)
                            : coverage_frame(app, grid, observed);
    check_coverage_control_grid(grid, frame == 0 ? initial : restored, 'M');
    if (wide && frame > 0) {
      CHECK(grid.at(2, 1).attrs == ansi_style);
      CHECK(grid.at(3, 1).attrs == ansi_style);
    }
    if (frame > 0) CHECK(wire.find(ansi_block) == std::string::npos);
    if (frame == 2) CHECK(wire.empty());
    CHECK(b.borrows.size() == 1);
    CHECK(b.acknowledgements.size() == 1);
    CHECK(c.submissions.empty());
    CHECK(c.state.content_dirty);
    CHECK(c.encoded_borrows.size() ==
          static_cast<std::size_t>(clipped ? 0 : frame + 1));
    CHECK(c.borrows.size() ==
          static_cast<std::size_t>(clipped || c.opaque ? 0 : frame + 1));
  });
  app.run(3, std::move(driver));
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors[0].severity == Severity::Warning);
  CHECK(app.errors[0].message == diagnostic);
}

auto check_ansi_frame_resize(bool pushed, Extent first, Extent second) -> void {
  ScrollPixelApp app;
  AnsiCoverageLeaf c(tfsupport::solid(1, 2, Pixel{12, 34, 56, 255}));
  constexpr Rect slot{0, 0, 1, 1};
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, slot}}));
  app.outer.set_geometry({2, 1, 1, 1});
  const auto source = app.current_size();
  if (pushed) REQUIRE(app.set_size({first.w, first.h}));
  const Screen* rendered = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    rendered = &screen;
    const Extent extent = frame == 0 ? first : second;
    if (!pushed && frame < 2) screen.resize(extent.w, extent.h);
    CHECK(Extent{screen.cols(), screen.rows()} == extent);
    const auto resize_source = app.current_size();
    CHECK(resize_source.cols == (pushed ? extent.w : source.cols));
    CHECK(resize_source.rows == (pushed ? extent.h : source.rows));
    app.outer.draw(screen);
    app.collect(app.outer);
    if (pushed && frame == 0) {
      REQUIRE(app.set_size({second.w, second.h}));
      CHECK(Extent{screen.cols(), screen.rows()} == first);
    }
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame, pushed, first.w, first.h, second.w, second.h);
    REQUIRE(rendered);
    const auto& wire = coverage_frame(app, grid, observed);
    const Extent extent = frame == 0 ? first : second;
    CHECK(Extent{rendered->cols(), rendered->rows()} == extent);
    check_ansi_raster(grid, 2);
    if (frame < 2) {
      // The all-default renderer grid still writes its last row and column.
      CHECK(wire.find(std::string(extent.w, ' ')) != std::string::npos);
      CHECK(grid.at(extent.w - 1, extent.h - 1).fg == 0xe0e0f0);
      CHECK(grid.at(extent.w - 1, extent.h - 1).bg == 0x0a0a14);
    } else {
      CHECK(wire.empty());
    }
    for (int y = 0; y < 8; ++y)
      if (y != 1) CHECK(grid.row_text(y) == std::string(12, ' '));
    CHECK(c.borrows.size() == static_cast<std::size_t>(frame == 0 ? 1 : 2));
    CHECK(c.acknowledgements ==
          std::vector<std::pair<Rect, std::uint64_t>>{{slot, 7}});
  });
  app.run(3, std::make_unique<AnsiRgbDriver>());
  CHECK(app.errors.empty());
}

} // namespace

TEST_CASE(
    "Later ordinary collection preserves accepted ANSI repair responsibility",
    "[scrollview][pixels][ansi-frame][ansi-frame-order]") {
  constexpr std::array steps{AnsiFrameStep{"BC..", 1, false, true},
                             AnsiFrameStep{"BQ..", 2, true}};
  check_ansi_frame_order(steps, true);
}

TEST_CASE("Reversed ANSI collection order repairs the exposed lower writer",
          "[scrollview][pixels][ansi-frame][ansi-frame-reversed]") {
  constexpr std::array steps{AnsiFrameStep{"CC..", 1, false, true},
                             AnsiFrameStep{"BQ..", 2, true}};
  check_ansi_frame_order(steps, false);
}

TEST_CASE("An unchanged accepted ANSI frame has no writes or borrows",
          "[scrollview][pixels][ansi-frame][ansi-frame-quiet]") {
  constexpr std::array steps{AnsiFrameStep{"BC..", 1, false, true},
                             AnsiFrameStep{"BC..", 1, false, true}};
  check_ansi_frame_order(steps, true);
}

TEST_CASE("An undamaged ordinary ANSI writer needs no repair borrow",
          "[scrollview][pixels][ansi-frame][ansi-frame-undamaged]") {
  constexpr std::array steps{AnsiFrameStep{"BC..", 1},
                             AnsiFrameStep{"BQ..", 1, true, false, true}};
  check_ansi_frame_order(steps, true);
}

TEST_CASE("An unavailable ordinary ANSI writer exposes its authored cell after "
          "damage",
          "[scrollview][pixels][ansi-frame][ansi-frame-unavailable]") {
  constexpr std::array steps{AnsiFrameStep{"BC..", 1, false, true},
                             AnsiFrameStep{"LQ..", 2, true, false, true}};
  check_ansi_frame_order(steps, true);
}

TEST_CASE("Refused ANSI repair preserves the accepted grid until retry",
          "[scrollview][pixels][ansi-frame][ansi-frame-retry]") {
  constexpr std::array steps{
      AnsiFrameStep{"BC..", 1, false, true},
      AnsiFrameStep{"BC..", 2, true, false, false, "BQ.."},
      AnsiFrameStep{"BQ..", 3, true}};
  check_ansi_frame_order(steps, true);
}

TEST_CASE("An Immediate crop refusal exposes Q when the ordinary writer leaves",
          "[scrollview][pixels][ansi-frame][ansi-frame-immediate]") {
  check_ansi_frame_omission(AnsiFrameRefusal::ImmediateCrop, "B...", "Q...",
                            placement_refusal);
}

TEST_CASE("An empty persistent image exposes Q when the ordinary writer leaves",
          "[scrollview][pixels][ansi-frame][ansi-frame-empty]") {
  check_ansi_frame_omission(
      AnsiFrameRefusal::Empty, "BQ..", "QQ..",
      "ScrollView pixel region: producer supplied an empty image");
}

TEST_CASE("Invalid supported RGBA exposes Q when the ordinary writer leaves",
          "[scrollview][pixels][ansi-frame][ansi-frame-invalid]") {
  check_ansi_frame_omission(
      AnsiFrameRefusal::Invalid, "BQ..", "QQ..",
      "pixel region: Rgba32 payload is 3 bytes, but 2x2 needs 16");
}

TEST_CASE(
    "An Exact boundary refusal exposes both wide cells when the writer leaves",
    "[scrollview][pixels][ansi-frame][ansi-frame-wide]") {
  check_ansi_frame_omission(
      AnsiFrameRefusal::Wide, "BB..", "[]..",
      "ScrollView pixel region: crop boundary splits a wide cell glyph");
}

TEST_CASE("A synchronous viewport refusal exposes the final clear on omission",
          "[scrollview][pixels][ansi-frame][ansi-frame-clear]") {
  check_ansi_frame_omission(AnsiFrameRefusal::Translucent, "B...", "....",
                            "draw_image: ansi_rgb refuses translucent RGBA");
}

TEST_CASE("Measured Exact placement and empty image have distinct warning "
          "transitions",
          "[scrollview][pixels][ansi-frame][ansi-frame-diagnostic]") {
  struct Step {
    int width;
    std::string_view visible;
    std::size_t warnings;
    std::size_t borrows;
  };
  constexpr std::array steps{
      Step{1, "Q...", 0, 0}, Step{1, "Q...", 1, 0}, Step{2, "QQ..", 1, 1},
      Step{2, "QQ..", 2, 2}, Step{1, "Q...", 2, 2}, Step{1, "Q...", 3, 2},
  };
  ScrollPixelApp app;
  auto& c = app.plate;
  c.art = Image{};
  c.placement.fit = PlacementFit::Exact;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, ansi_producer}}));
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  REQUIRE(driver->reported_cell_pixel_size() == Extent{1, 2});
  REQUIRE(driver->supports_image_placement(c.placement));
  app.paint = [&](Screen& screen, int frame) {
    app.outer.set_geometry({2, 1, steps[frame].width, 1});
    app.outer.draw(screen);
    app.collect(app.outer);
    screen.write_text(8, 1, "M", ansi_fg, ansi_bg);
  };
  tfsupport::TerminalGrid grid(12, 8);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    check_coverage_control_grid(grid, steps[frame].visible, 'M');
    CHECK(wire.find(ansi_block) == std::string::npos);
    if (frame % 2 == 1) CHECK(wire.empty());
    CHECK(app.errors.size() == steps[frame].warnings);
    CHECK(c.borrows.size() == steps[frame].borrows);
    CHECK(c.submissions.empty());
  });
  app.run(static_cast<int>(steps.size()), std::move(driver));
  REQUIRE(app.errors.size() == 3);
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    CHECK(error.source == "app");
  }
  CHECK(app.errors[0].message == placement_refusal);
  CHECK(app.errors[1].message ==
        "ScrollView pixel region: producer supplied an empty image");
  CHECK(app.errors[2].message == placement_refusal);
}

TEST_CASE(
    "Equal-area Screen resize repairs the visible ANSI raster after the diff",
    "[scrollview][pixels][ansi-frame][ansi-frame-resize-direct]") {
  check_ansi_frame_resize(false, {12, 4}, {8, 6});
}

TEST_CASE(
    "Equal-area Screen resize repairs the raster in the opposite direction",
    "[scrollview][pixels][ansi-frame][ansi-frame-resize-reverse]") {
  check_ansi_frame_resize(false, {8, 6}, {12, 4});
}

TEST_CASE(
    "Pushed equal-area size invalidates the cell diff and repairs live rasters",
    "[scrollview][pixels][ansi-frame][ansi-frame-resize-pushed]") {
  check_ansi_frame_resize(true, {12, 4}, {8, 6});
}

// Public #418 comparison. This suffix is appended unchanged to both arms.
#include <charconv>
#include <iostream>

namespace {

constexpr int grid_cols = 12;
constexpr int grid_rows = 8;
constexpr Rect grid_b_one{2, 1, 1, 1};
constexpr Rect grid_c_full{2, 1, 2, 1};
constexpr Pixel grid_blue{29, 137, 211, 255};
constexpr Pixel grid_copper{12, 34, 56, 255};
constexpr int grid_bold = 4;
constexpr int grid_reverse = 8;

constexpr std::string_view stationary_other_wide = "語";

struct ContractCell {
  char mark{'.'};
  int fg{-1};
  int bg{-1};
  int style{0};
};

// Finite projection of the bytes used by these cases: CUP, SGR, ASCII,
// U+2580 and U+754C. A printable write into either half erases the old pair.
struct ContractGrid {
  enum class Sgr { Basic, ParentWide };

  std::array<std::array<ContractCell, grid_cols>, grid_rows> cells{};
  int x{0}, y{0};
  int fg{-1}, bg{-1}, style{0};

  // Opt in for the stationary-cover scalar control.
  bool recognize_second_wide{false};

  auto feed(std::string_view wire, Sgr sgr = Sgr::Basic) -> std::string {
    std::string writes;
    while (!wire.empty()) {
      if (wire.starts_with("\033[")) {
        const auto end = wire.find_first_not_of("0123456789;", 2);
        REQUIRE(end != std::string_view::npos);
        std::array<int, 5> params{};
        std::size_t n = 0;
        auto args = wire.substr(2, end - 2);
        while (!args.empty()) {
          REQUIRE(n < params.size());
          const auto sep = args.find(';');
          const auto num = args.substr(0, sep);
          const auto [ptr, ec] =
              std::from_chars(num.data(), num.data() + num.size(), params[n++]);
          REQUIRE(ec == std::errc{});
          REQUIRE(ptr == num.data() + num.size());
          if (sep == std::string_view::npos) break;
          args.remove_prefix(sep + 1);
        }
        if (wire[end] == 'H') {
          REQUIRE(n == 2);
          y = params[0] - 1;
          x = params[1] - 1;
        } else {
          REQUIRE(wire[end] == 'm');
          if (n == 5) {
            REQUIRE((params[0] == 38 || params[0] == 48));
            REQUIRE(params[1] == 2);
            (params[0] == 38 ? fg : bg) =
                (params[2] << 16) | (params[3] << 8) | params[4];
          } else {
            REQUIRE(n == 1);
            switch (params[0]) {
              case 0:
                fg = bg = -1;
                style = 0;
                break;
              case 1:
                REQUIRE(sgr == Sgr::ParentWide);
                style |= grid_bold;
                break;
              case 3: style |= 1; break;
              case 4: style |= 2; break;
              case 7:
                REQUIRE(sgr == Sgr::ParentWide);
                style |= grid_reverse;
                break;
              default: FAIL("Unexpected SGR");
            }
          }
        }
        wire.remove_prefix(end + 1);
        continue;
      }

      int width = 1;
      auto bytes = std::size_t{1};
      char mark = wire.front();
      if (wire.starts_with("界")) {
        mark = '[';
        width = 2;
        bytes = 3;
      } else if (recognize_second_wide &&
                 wire.starts_with(stationary_other_wide)) {
        mark = '{';
        width = 2;
        bytes = stationary_other_wide.size();
      } else if (wire.starts_with("▀")) {
        REQUIRE(fg == bg);
        REQUIRE(style == 0);
        REQUIRE((fg == 0x1d89d3 || fg == 0x0c2238));
        mark = fg == 0x1d89d3 ? 'B' : 'C';
        bytes = 3;
      } else {
        REQUIRE((mark >= ' ' && mark <= '~'));
        if (recognize_second_wide)
          REQUIRE((mark != '[' && mark != ']' && mark != '{'));
        if (mark == ' ') mark = '.';
      }
      REQUIRE((y >= 0 && y < grid_rows && x >= 0 && x + width <= grid_cols));
      auto& row = cells[y];
      for (int col = x; col < x + width; ++col) {
        if (row[col].mark == '[') row[col + 1] = {};
        if (recognize_second_wide && row[col].mark == '{') row[col + 1] = {};
        if (row[col].mark == ']') row[col - 1] = {};
        row[col] = {};
      }
      row[x] = {mark, fg, bg, style};
      if (width == 2) row[x + 1] = {']', fg, bg, style};
      if (y == 1 && x >= 2 && x <= 5) {
        writes += static_cast<char>('0' + x);
        writes += mark;
      }
      x += width;
      wire.remove_prefix(bytes);
    }
    return writes;
  }

  auto row(int at) const -> std::string {
    std::string marks;
    for (const auto& cell : cells[at])
      marks += cell.mark;
    return marks;
  }
};

auto grid_hex(std::string_view wire) -> std::string {
  constexpr std::string_view hex = "0123456789abcdef";
  std::string result;
  for (const unsigned char c : wire) {
    result += hex[c >> 4];
    result += hex[c & 15];
  }
  return result;
}

enum class GridPayload { Pixels, Null, Empty, ExactAsset };

struct ContractLeaf final : Widget {
  Image art;
  EncodedImage encoded;
  Image empty{};
  GridPayload payload;
  PixelRegionState state{PixelRegionMode::Persistent, true, 31};
  ImagePlacementOptions placement{};
  char text;
  int queries{0}, borrows{0}, acks{0};
  Rect last_ack{};
  std::uint64_t last_revision{0};

  ContractLeaf(int width, Pixel color, char label,
               GridPayload route = GridPayload::Pixels)
      : art(tfsupport::solid(width, 2, color)),
        encoded{ImageFormat::Rgba32, std::as_bytes(art.pixels()), {width, 2}},
        payload(route), text(label) {}

  auto draw(Screen& screen) -> void override {
    const auto r = rect();
    const auto text_view = std::string_view{&text, 1};
    for (int col = r.x; col < r.x + r.w; ++col)
      screen.write_text(col, r.y, text_view, ansi_fg, ansi_bg, ansi_style);
  }
  auto pixel_regions() -> std::vector<Rect> override { return {rect()}; }
  auto pixel_region_state(Rect) const noexcept -> PixelRegionState override {
    return state;
  }
  auto pixel_placement(Rect) const noexcept -> ImagePlacementOptions override {
    return placement;
  }
  auto draw_encoded_pixels(Rect) -> const EncodedImage* override {
    ++queries;
    return payload == GridPayload::ExactAsset ? &encoded : nullptr;
  }
  auto draw_pixels(Rect, Extent) -> const Image* override {
    ++borrows;
    if (payload == GridPayload::Null) return nullptr;
    return payload == GridPayload::Empty ? &empty : &art;
  }
  auto pixel_region_submitted(Rect region, std::uint64_t rev) noexcept
      -> void override {
    ++acks;
    last_ack = region;
    last_revision = rev;
    if (rev == state.content_revision) state.content_dirty = false;
  }

  auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
      -> void override {
    pixel_region_submitted(region, revision);
  }
};

struct ContractStep {
  // Lowercase draws, uppercase collects B and C. S and W write text, '-' is
  // an explicit default fill, and X clears Screen after collection.
  std::string_view calls;
  std::string_view accepted;
  Rect view{grid_c_full};
  std::string_view refused{};
  bool quiet{false};
  std::string_view exact_writes{};
};

auto check_grid(const ContractGrid& grid, std::string_view middle) -> void {
  CHECK(grid.row(1) == std::string("..") + std::string(middle) + "..M...");
  for (int y = 0; y < grid_rows; ++y)
    if (y != 1) CHECK(grid.row(y) == std::string(grid_cols, '.'));
  for (int x = 0; x < grid_cols; ++x) {
    const auto& cell = grid.cells[1][x];
    CAPTURE(x, cell.mark, cell.fg, cell.bg, cell.style);
    if (std::string_view{"LQS[]"}.find(cell.mark) != std::string_view::npos) {
      CHECK(cell.fg == 0x0d578e);
      CHECK(cell.bg == 0x291663);
      CHECK(cell.style == 3);
    }
    if (cell.mark == 'M') {
      CHECK(cell.fg == 0x0d578e);
      CHECK(cell.bg == 0x291663);
      CHECK(cell.style == 0);
    }
  }
}

auto run_contract_grid(std::span<const ContractStep> steps, ContractLeaf& b,
                       ContractLeaf& c, Rect slot, int b_acks, int c_acks,
                       std::span<const std::string_view> warnings = {},
                       bool may_repeat_last_warning = false) -> void {
  ScrollPixelApp app;
  ContractGrid display;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&c, slot}}));
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  REQUIRE(driver->reported_cell_pixel_size() == Extent{1, 2});
  REQUIRE(driver->preferred_pixel_extent({0, 0, 1, 1}) == Extent{1, 2});
  REQUIRE(driver->supports_image_placement(c.placement));
  REQUIRE(driver->supports_image_format(ImageFormat::Rgba32));

  app.paint = [&](Screen& screen, int frame) {
    const auto& step = steps[frame];
    REQUIRE(screen.cols() == grid_cols);
    REQUIRE(screen.rows() == grid_rows);
    app.sink.refuse = !step.refused.empty();
    app.outer.set_geometry(step.view);
    for (const char call : step.calls) {
      switch (call) {
        case 'b': b.draw(screen); break;
        case 'B': app.collect(b); break;
        case 'c': app.outer.draw(screen); break;
        case 'C': app.collect(app.outer); break;
        case 'S':
          screen.write_text(2, 1, "S", ansi_fg, ansi_bg, ansi_style);
          break;
        case 'W':
          screen.write_text(2, 1, "界", ansi_fg, ansi_bg, ansi_style);
          REQUIRE(screen.text_at(3, 1) == std::string_view("\0", 1));
          break;
        case '-': {
          const Cell blank;
          screen.fill_rect(2, 1, 1, 1, blank.fg, blank.bg, blank.attrs);
          REQUIRE(std::as_const(screen).at(2, 1) == blank);
          break;
        }
        case 'X': screen.clear(); break;
        default: FAIL("Unknown caller step");
      }
    }
    screen.write_text(8, 1, "M", ansi_fg, ansi_bg);
  };

  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const auto& step = steps[frame];
    CAPTURE(frame, step.calls, step.accepted, step.refused);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    const bool accepted = step.refused.empty();
    CHECK(app.sink.accepted.back() == accepted);
    CHECK(observed.output_accepted == accepted);
    const auto& wire = app.sink.writes.back();
    auto attempted = display;
    const auto writes = attempted.feed(wire);
    if (app.sink.accepted.back()) display = attempted;
    std::cout << "GRID frame=" << frame << " calls=" << step.calls
              << " accepted=" << app.sink.accepted.back()
              << " expected=" << step.accepted << " display=" << display.row(1)
              << " attempted=" << attempted.row(1) << " writes=" << writes
              << " b=" << b.queries << '/' << b.borrows << '/' << b.acks
              << " c=" << c.queries << '/' << c.borrows << '/' << c.acks
              << " errors=" << app.errors.size() << " bytes=" << wire.size()
              << " hex=" << grid_hex(wire) << '\n';
    CAPTURE(writes);
    check_grid(display, step.accepted);
    if (!accepted) check_grid(attempted, step.refused);
    if (step.quiet) CHECK(wire.empty());
    if (!step.exact_writes.empty()) CHECK(writes == step.exact_writes);
    CHECK(b.acks <= b_acks);
    CHECK(c.acks <= c_acks);
    if (!accepted) {
      CHECK(b.acks == b_acks);
      CHECK(c.acks == c_acks);
    }
  });
  app.run(static_cast<int>(steps.size()), std::move(driver));
  CHECK(b.acks == b_acks);
  CHECK(c.acks == c_acks);
  if (b.acks > 0) {
    CHECK(b.last_ack == b.rect());
    CHECK(b.last_revision == 31);
  }
  if (c.acks > 0) {
    CHECK(c.last_ack == slot);
    CHECK(c.last_revision == 31);
  }
  for (const auto& error : app.errors)
    std::cout << "GRID warning=" << error.source << '/' << error.message
              << '\n';
  REQUIRE(app.errors.size() >= warnings.size());
  if (!may_repeat_last_warning) REQUIRE(app.errors.size() == warnings.size());
  for (std::size_t i = 0; i < app.errors.size(); ++i) {
    CHECK(app.errors[i].severity == Severity::Warning);
    CHECK(app.errors[i].message == warnings[std::min(i, warnings.size() - 1)]);
  }
}

} // namespace

TEST_CASE(
    "ANSI projection invalidates both halves of either overwritten wide cell",
    "[ansi-grid-contract][grid-model]") {
  ContractGrid grid;
  CHECK(grid.feed("\033[2;3H\033[38;2;13;87;142m\033[48;2;41;22;99m"
                  "\033[3m\033[4m界Z") == "2[4Z");
  CHECK(grid.row(1) == "..[]Z.......");
  CHECK(grid.cells[1][3].style == 3);
  auto lead = grid;
  auto tail = grid;
  constexpr std::string_view blue =
      "\033[0m\033[38;2;29;137;211m\033[48;2;29;137;211m▀";
  CHECK(lead.feed(std::string("\033[2;3H") + std::string(blue)) == "2B");
  CHECK(lead.row(1) == "..B.Z.......");
  CHECK(tail.feed(std::string("\033[2;4H") + std::string(blue)) == "3B");
  CHECK(tail.row(1) == "...BZ.......");
  CHECK(grid.feed("\033[2;2H界") == "");
  CHECK(grid.row(1) == ".[].Z.......");
}

namespace {

auto check_parent_wide_edge(bool cover_tail, bool truecolor, bool full_diff,
                            bool refuse_cover, bool refuse_restore) -> void {
  constexpr int row = 1;
  constexpr int lead = 2;
  constexpr int tail = 3;
  constexpr int parked = 7;
  constexpr std::string_view wide = "界";
  constexpr std::string_view continuation{"\0", 1};
  constexpr auto parent_style = Attr::Bold | ansi_style;
  constexpr Rgb left_fg{60, 91, 120}, left_bg{12, 24, 36};
  constexpr Rgb right_fg{170, 130, 90}, right_bg{33, 44, 55};

  struct Step {
    bool covered;
    bool refused;
  };
  // Keep the cover or restore request identical on the retry.
  std::vector<Step> steps{{false, false}};
  if (refuse_cover) steps.push_back({true, true});
  steps.push_back({true, false});
  if (refuse_restore) steps.push_back({false, true});
  steps.push_back({false, false});

  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(
      std::array{ScrollViewItem{&app.plate, {0, 0, 1, 1}}}));
  std::unique_ptr<TerminalDriver> selected;
  if (truecolor)
    selected = std::make_unique<AnsiRgbDriver>();
  else
    selected = std::make_unique<FallbackDriver>();

  const int cover_col = cover_tail ? tail : lead;
  std::array<Cell, 2> authored_pair{};
  bool covered_lead_matches_parent = false;
  bool covered_tail_changed = false;
  app.paint = [&](Screen& screen, int frame) {
    const auto& step = steps[frame];
    app.sink.refuse = step.refused;
    screen.write_text(lead - 1, row, "L", left_fg, left_bg, Attr::Reverse);
    REQUIRE(screen.write_text(lead, row, wide, ansi_fg, ansi_bg,
                              parent_style) == 2);
    screen.write_text(tail + 1, row, "R", right_fg, right_bg);

    const Screen& cells = screen;
    const std::array parent{cells.at(lead, row), cells.at(tail, row)};
    if (frame == 0) authored_pair = parent;
    CHECK(parent == authored_pair);

    const int child_col = step.covered ? cover_col : parked;
    app.outer.set_geometry({child_col, row, 1, 1});
    app.outer.draw(screen);
    CHECK(cells.text_at(child_col, row) == "Q");
    if (step.covered) {
      // The frozen trailing-edge cover leaves the lead byte-for-byte equal
      // to the parent's lead while replacing the continuation with Q.
      // Record the lead comparison without requiring that broken pairing.
      covered_lead_matches_parent = cells.at(lead, row) == authored_pair[0];
      covered_tail_changed = cells.at(tail, row) != authored_pair[1];
      if (cover_tail) CHECK(covered_tail_changed);
    } else {
      CHECK(cells.at(lead, row) == authored_pair[0]);
      CHECK(cells.at(tail, row) == authored_pair[1]);
      CHECK(cells.text_at(lead, row) == wide);
      CHECK(cells.text_at(tail, row) == continuation);
    }
  };

  const auto check_row = [&](const ContractGrid& grid, bool covered) {
    const std::string_view expected = !covered     ? ".L[]R..Q...."
                                      : cover_tail ? ".L.QR......."
                                                   : ".LQ.R.......";
    CHECK(grid.row(row) == expected);
    const auto check_style = [&](int col, int fg, int bg, int style) {
      CAPTURE(col);
      const auto& cell = grid.cells[row][col];
      CHECK(cell.fg == (truecolor ? fg : -1));
      CHECK(cell.bg == (truecolor ? bg : -1));
      CHECK(cell.style == style);
    };
    check_style(lead - 1, 0x3c5b78, 0x0c1824, grid_reverse);
    check_style(tail + 1, 0xaa825a, 0x212c37, 0);
    check_style(covered ? cover_col : parked, 0xc8c8c8, 0, 0);
    if (!covered) {
      const int style = grid_bold | (truecolor ? 3 : 0); // italic and underline
      check_style(lead, 0x0d578e, 0x291663, style);
      check_style(tail, 0x0d578e, 0x291663, style);
    }
  };

  ContractGrid display;
  bool expected_covered = false;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    const auto& step = steps[frame];
    CAPTURE(frame, step.covered, step.refused, covered_lead_matches_parent,
            covered_tail_changed);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    REQUIRE(app.sink.accepted.size() == app.sink.writes.size());
    const bool accepted = app.sink.accepted.back();
    CHECK(accepted == !step.refused);
    CHECK(observed.output_accepted == accepted);

    const auto& wire = app.sink.writes.back();
    CHECK(observed.bytes.total() == wire.size());
    auto attempted = display;
    const auto writes = attempted.feed(wire, ContractGrid::Sgr::ParentWide);
    CAPTURE(writes);
    const std::string_view required = !step.covered ? "2["
                                      : cover_tail  ? "3Q"
                                                    : "2Q";
    CHECK(writes.find(required) != std::string::npos);
    {
      INFO("Attempted frame applied to a copy of the accepted display");
      check_row(attempted, step.covered);
    }

    if (accepted) display = std::move(attempted);
    if (!step.refused) expected_covered = step.covered;
    {
      INFO("Display after the sink decision");
      check_row(display, expected_covered);
    }

    // Same cell dimensions, with App's normal resize-time diff invalidation
    // on the next frame. The incremental arm never requests this repaint.
    if (full_diff && static_cast<std::size_t>(app.frame) < steps.size())
      REQUIRE(app.set_size({grid_cols, grid_rows}));
  });

  app.run(static_cast<int>(steps.size()), std::move(selected));
  CHECK(app.frame == static_cast<int>(steps.size()));
  const auto refusals = static_cast<std::size_t>(refuse_cover + refuse_restore);
  REQUIRE(app.errors.size() == refusals);
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    CHECK(error.source == "sink");
    CHECK(error.message == "refused");
  }
}

} // namespace

TEST_CASE("ScrollView restores a parent wide glyph after covering either half",
          "[scrollview][wide-parent]") {
  const bool cover_tail = GENERATE(false, true);
  const bool truecolor = GENERATE(false, true);
  const bool refuse_cover = GENERATE(false, true);
  const bool refuse_restore = GENERATE(false, true);
  CAPTURE(cover_tail, truecolor, refuse_cover, refuse_restore);

  SECTION("incremental cell diffs") {
    check_parent_wide_edge(cover_tail, truecolor, false, refuse_cover,
                           refuse_restore);
  }
  SECTION("full cell diffs") {
    check_parent_wide_edge(cover_tail, truecolor, true, refuse_cover,
                           refuse_restore);
  }
}

TEST_CASE("ScrollView preserves a stationary tail cover over a changed parent",
          "[scrollview][wide-parent-stationary]") {
  const bool truecolor = GENERATE(false, true);
  const bool change_scalar = GENERATE(false, true);
  CAPTURE(truecolor, change_scalar);

  const auto run = [&](bool refuse_change, bool force_change) {
    constexpr int row = 1, lead = 2, tail = 3, parked = 7, distant = 9;
    constexpr int witness_row = 3;
    constexpr Rgb left_fg{60, 91, 120}, left_bg{12, 24, 36};
    constexpr Rgb right_fg{170, 130, 90}, right_bg{33, 44, 55};
    constexpr std::string_view continuation{"\0", 1};
    const std::string_view changed_glyph =
        change_scalar ? stationary_other_wide : "界";
    const auto changed_attrs =
        change_scalar ? ansi_style : (Attr::Bold | ansi_style);

    struct Step {
      bool changed{true};
      bool covered{true};
      bool distant_damage{false};
      bool refused{false};
      bool quiet_overlap{false};
    };
    std::vector<Step> steps{{.changed = false}, {.refused = refuse_change}};
    if (refuse_change) steps.push_back({});
    steps.push_back({.quiet_overlap = true});
    steps.push_back({.distant_damage = true, .quiet_overlap = true});
    steps.push_back({.covered = false, .distant_damage = true});

    ScrollPixelApp app;
    REQUIRE(app.outer.set_items(
        std::array{ScrollViewItem{&app.plate, {0, 0, 1, 1}}}));
    std::unique_ptr<TerminalDriver> selected;
    if (truecolor)
      selected = std::make_unique<AnsiRgbDriver>();
    else
      selected = std::make_unique<FallbackDriver>();

    Cell initial_parent{}, initial_child{};
    app.paint = [&](Screen& screen, int frame) {
      const auto& step = steps[frame];
      app.sink.refuse = step.refused;
      const auto glyph = step.changed ? changed_glyph : "界";
      const auto attrs = step.changed ? changed_attrs : ansi_style;
      screen.write_text(lead - 1, row, "L", left_fg, left_bg, Attr::Reverse);
      REQUIRE(screen.write_text(lead, row, glyph, ansi_fg, ansi_bg, attrs) ==
              2);
      screen.write_text(tail + 1, row, "R", right_fg, right_bg);
      if (step.distant_damage)
        screen.write_text(distant, row, "D", ansi_fg, ansi_bg, Attr::Reverse);
      // This off-row change distinguishes the refused and committed grids
      // even when the stationary cover makes their overlap look identical.
      if (refuse_change && step.changed)
        screen.write_text(distant, witness_row, "W", ansi_fg, ansi_bg);

      const Screen& cells = screen;
      REQUIRE(cells.text_at(lead, row) == glyph);
      REQUIRE(cells.text_at(tail, row) == continuation);
      if (frame == 0) initial_parent = cells.at(lead, row);
      CHECK((cells.at(lead, row) != initial_parent) == step.changed);

      const int child_col = step.covered ? tail : parked;
      app.outer.set_geometry({child_col, row, 1, 1});
      app.outer.draw(screen);
      REQUIRE(cells.text_at(child_col, row) == "Q");
      if (frame == 0) initial_child = cells.at(child_col, row);
      CHECK(cells.at(child_col, row) == initial_child);
      if (!step.covered) {
        CHECK(cells.text_at(lead, row) == changed_glyph);
        CHECK(cells.text_at(tail, row) == continuation);
      }
    };

    const auto check_display = [&](const ContractGrid& grid, const Step& step) {
      std::string expected = step.covered ? ".L.QR......." : ".L[]R..Q....";
      if (!step.covered && change_scalar) expected[lead] = '{';
      if (step.distant_damage) expected[distant] = 'D';
      CHECK(grid.row(row) == expected);
      const bool witness = refuse_change && step.changed;
      for (int y = 0; y < grid_rows; ++y) {
        if (y == row) continue;
        std::string expected_row(grid_cols, '.');
        if (witness && y == witness_row) expected_row[distant] = 'W';
        CAPTURE(y);
        CHECK(grid.row(y) == expected_row);
      }

      const auto check_style = [&](int y, int col, int fg, int bg, int style) {
        CAPTURE(y, col);
        const auto& cell = grid.cells[y][col];
        CHECK(cell.fg == (truecolor ? fg : -1));
        CHECK(cell.bg == (truecolor ? bg : -1));
        CHECK(cell.style == style);
      };
      check_style(row, lead - 1, 0x3c5b78, 0x0c1824, grid_reverse);
      check_style(row, tail + 1, 0xaa825a, 0x212c37, 0);
      check_style(row, step.covered ? tail : parked, 0xc8c8c8, 0, 0);
      if (step.distant_damage)
        check_style(row, distant, 0x0d578e, 0x291663, grid_reverse);
      if (witness) check_style(witness_row, distant, 0x0d578e, 0x291663, 0);
      if (!step.covered) {
        const int style = (change_scalar ? 0 : grid_bold) | (truecolor ? 3 : 0);
        check_style(row, lead, 0x0d578e, 0x291663, style);
        check_style(row, tail, 0x0d578e, 0x291663, style);
      }
    };

    ContractGrid display;
    display.recognize_second_wide = true;
    int last_accepted_frame = 0;
    app.set_frame_observer([&](const FrameObservation& observed) {
      const int frame = app.frame - 1;
      const auto& step = steps[frame];
      CAPTURE(frame, step.refused, step.distant_damage, step.covered);
      REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
      REQUIRE(app.sink.accepted.size() == app.sink.writes.size());
      const bool accepted = app.sink.accepted.back();
      CHECK(accepted == !step.refused);
      CHECK(observed.output_accepted == accepted);

      auto attempted = display;
      const auto writes =
          attempted.feed(app.sink.writes.back(), ContractGrid::Sgr::ParentWide);
      CAPTURE(writes);
      {
        INFO("Attempted sink write projected before acceptance or retry");
        check_display(attempted, step);
      }
      if (step.covered) {
        const auto child_write = writes.rfind("3Q");
        for (const std::string_view wide_write : {"2[", "2{"}) {
          const auto at = writes.rfind(wide_write);
          if (at != std::string::npos)
            CHECK((child_write != std::string::npos && child_write > at));
        }
      } else {
        CHECK(writes.find(change_scalar ? "2{" : "2[") != std::string::npos);
      }
      if (step.quiet_overlap) CHECK(writes.empty());
      if (force_change && frame == 1)
        CHECK(writes.find("4R") != std::string::npos);

      if (accepted) display = std::move(attempted);
      if (!step.refused) last_accepted_frame = frame;
      {
        INFO("Display committed according to the sink decision");
        check_display(display, steps[last_accepted_frame]);
      }

      // Force only the change frame so the later repeats are incremental.
      if (force_change && frame == 0)
        REQUIRE(app.set_size({grid_cols, grid_rows}));
    });

    app.run(static_cast<int>(steps.size()), std::move(selected));
    CHECK(app.frame == static_cast<int>(steps.size()));
    REQUIRE(app.errors.size() == static_cast<std::size_t>(refuse_change));
    if (refuse_change) {
      CHECK(app.errors.front().severity == Severity::Warning);
      CHECK(app.errors.front().source == "sink");
      CHECK(app.errors.front().message == "refused");
    }
  };

  SECTION("accepted incremental change") {
    run(false, false);
  }
  SECTION("refused incremental change with identical retry") {
    run(true, false);
  }
  SECTION("forced full repaint on change") {
    run(false, true);
  }
}

TEST_CASE(
    "An intervening default fill leaves the final collected raster eligible",
    "[ansi-grid-contract][grid-before]") {
  ContractLeaf b(1, grid_blue, 'L'), c(2, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  constexpr std::array steps{
      ContractStep{"bBcCS", "CC..", grid_c_full, {}, false, "2S3.4.5.2B2C3C"},
      ContractStep{"bBc-C", "CC.."},
      ContractStep{"bBc-C", "CC..", grid_c_full, {}, true}};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 1, 1);
}

TEST_CASE(
    "Omitting a collected raster lets a late blank erase its accepted cell",
    "[ansi-grid-contract][grid-after]") {
  ContractLeaf b(1, grid_copper, 'L'), c(1, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  constexpr Rect right{3, 1, 1, 1};
  constexpr std::array steps{
      ContractStep{"bBcC", "CC..", right},
      // Keep drawing B's authored text, but omit B from pixel collection.
      // The late fill clears that text while C remains eligible.
      ContractStep{"bcC-", ".C..", right, {}, false, "2."},
      ContractStep{"bcC-", ".C..", right, {}, true}};
  run_contract_grid(steps, b, c, {0, 0, 1, 1}, 1, 1);
  CHECK(b.queries == 1);
  CHECK(b.borrows == 1);
  CHECK(c.queries == 1);
  CHECK(c.borrows == 1);
}

TEST_CASE("The unchanged late cell and clean rasters make a quiet repeat",
          "[ansi-grid-contract][grid-quiet]") {
  ContractLeaf b(1, grid_blue, 'L'), c(2, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  constexpr std::array steps{
      ContractStep{"bBcCS", "CC.."},
      ContractStep{"bBcCS", "CC..", grid_c_full, {}, true},
      ContractStep{"bBcCS", "CC..", grid_c_full, {}, true}};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 1, 1);
  CHECK(b.borrows == 1);
  CHECK(c.borrows == 1);
}

TEST_CASE(
    "A refused write leaves the accepted grid and retries the intervening fill",
    "[ansi-grid-contract][grid-retry]") {
  ContractLeaf b(1, grid_blue, 'L'), c(2, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  constexpr std::array steps{
      ContractStep{"bBcCS", "CC.."},
      ContractStep{"bBc-C", "CC..", grid_c_full, "CC.."},
      ContractStep{"bBc-C", "CC.."},
      ContractStep{"bBc-C", "CC..", grid_c_full, {}, true}};
  constexpr std::array sink_warning{std::string_view{"refused"}};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 1, 1, sink_warning);
}

TEST_CASE(
    "Wide boundary refusal preserves both cells of a continuing clean raster",
    "[ansi-grid-contract][grid-wide]") {
  const bool undamaged = GENERATE(false, true);
  CAPTURE(undamaged);
  ContractLeaf b(2, grid_blue, 'L'),
      c(1, grid_copper, 'Q', GridPayload::ExactAsset);
  b.set_geometry(grid_c_full);
  c.placement.fit = PlacementFit::Exact;
  const std::array steps{ContractStep{undamaged ? "bBW" : "bB", "BB.."},
                         ContractStep{"bBcWC", "BB.."},
                         ContractStep{"bBcWC", "BB..", grid_c_full, {}, true}};
  constexpr std::array warning{std::string_view{
      "ScrollView pixel region: crop boundary splits a wide cell glyph"}};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 1, 0, warning);
  CHECK(c.queries == 2);
  CHECK(c.borrows == 0);
  if (undamaged) CHECK(b.borrows == 1);
}

TEST_CASE("Exact fallback is exposed on omission for null, empty and oversized "
          "payloads",
          "[ansi-grid-contract][grid-exact]") {
  const auto payload =
      GENERATE(GridPayload::Null, GridPayload::Empty, GridPayload::ExactAsset);
  CAPTURE(payload);
  ContractLeaf b(1, grid_blue, 'L'), c(3, grid_copper, 'Q', payload);
  b.set_geometry(grid_b_one);
  c.placement.fit = PlacementFit::Exact;
  constexpr std::array steps{ContractStep{"bBcC", "BQ.."},
                             ContractStep{"cC", "QQ.."},
                             ContractStep{"cC", "QQ..", grid_c_full, {}, true}};
  constexpr std::array empty_warning{std::string_view{
      "ScrollView pixel region: producer supplied an empty image"}};
  constexpr std::array oversized_warning{std::string_view{
      "pixel region: PlacementFit::Exact needs 3x2 pixels but "
      "2x1 cells hold only 2x2 -- size the rect with image_cell_extent()"}};
  auto warnings = std::span<const std::string_view>{};
  if (payload == GridPayload::Empty) warnings = empty_warning;
  if (payload == GridPayload::ExactAsset) warnings = oversized_warning;
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 1, 0, warnings);
  CHECK(c.queries == 3);
  CHECK(c.borrows == (payload == GridPayload::ExactAsset ? 0 : 3));
  CHECK(c.state.content_dirty);
}

TEST_CASE(
    "Ordinary Immediate omission reveals the clear at a newly refused crop",
    "[ansi-grid-contract][grid-immediate]") {
  ContractLeaf b(1, grid_blue, 'L'), c(2, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  b.state.mode = PixelRegionMode::Immediate;
  constexpr std::array steps{ContractStep{"bBcC", "B.CC", {4, 1, 2, 1}},
                             ContractStep{"cCX", "....", grid_b_one},
                             ContractStep{"cCX", "....", grid_b_one, {}, true}};
  constexpr std::array warning{placement_refusal};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 0, 1, warning);
  CHECK(b.borrows == 1);
  CHECK(c.borrows == 1);
}

TEST_CASE(
    "Authored draw order survives both collection and submission refusals",
    "[ansi-grid-contract][grid-double]") {
  const bool translucent = GENERATE(true, false);
  CAPTURE(translucent);
  Pixel blue = grid_blue;
  if (translucent) blue.a = 127;
  ContractLeaf b(1, blue, 'L'), c(2, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  const std::array steps{
      ContractStep{"bcBC", translucent ? "Q..." : "B...", grid_b_one},
      ContractStep{"bcBC", translucent ? "Q..." : "B...", grid_b_one, {}, true},
      ContractStep{
          "bcBC", translucent ? "Q..." : "B...", grid_b_one, {}, true}};
  constexpr std::array warnings{
      placement_refusal,
      std::string_view{"draw_image: ansi_rgb refuses translucent RGBA"}};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, translucent ? 0 : 1, 0,
                    std::span{warnings}.first(translucent ? 2 : 1),
                    translucent);
  CHECK(c.queries == 0);
  CHECK(b.borrows == (translucent ? 3 : 1));
}

TEST_CASE("Reversing only collection changes the top raster with fixed "
          "authored order",
          "[ansi-grid-contract][grid-order]") {
  const bool reverse = GENERATE(false, true);
  CAPTURE(reverse);
  ContractLeaf b(1, grid_blue, 'L'), c(2, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  const std::string_view calls = reverse ? "bcCB" : "bcBC";
  const std::string_view visible = reverse ? "BC.." : "CC..";
  const std::string_view first_writes =
      reverse ? "2.3.4.5.2C3C2B" : "2.3.4.5.2B2C3C";
  const std::array steps{
      ContractStep{calls, visible, grid_c_full, {}, false, first_writes},
      ContractStep{calls, visible, grid_c_full, {}, true}};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 1, 1);
  CHECK(b.borrows == 1);
  CHECK(c.borrows == 1);
}

// Extension to the frozen real App fixtures. The original grid-after
// selector remains in controls-original.cpp with its earlier policy.
TEST_CASE(
    "Accepted fallback is erased even when both renderer shadows are blank",
    "[accepted-display][accepted-omission]") {
  constexpr Pixel blue{29, 137, 211, 127};
  constexpr Pixel copper{12, 34, 56, 63};
  ContractLeaf b(1, blue, 'L'), c(2, copper, 'Q');
  b.set_geometry(grid_b_one);
  constexpr std::array steps{
      ContractStep{"bcBC", "QQ.."},
      ContractStep{"bcBC", "QQ..", grid_c_full, {}, true},
      ContractStep{"", "...."},
      ContractStep{"", "....", grid_c_full, {}, true}};
  constexpr std::string_view alpha{
      "draw_image: ansi_rgb refuses translucent RGBA"};
  constexpr std::array warnings{alpha, alpha, alpha};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 0, 0, warnings);
}

TEST_CASE("A refused fallback change preserves the accepted row until retry",
          "[accepted-display][accepted-refusal]") {
  constexpr Pixel blue{29, 137, 211, 127};
  constexpr Pixel copper{12, 34, 56, 63};
  ContractLeaf b(1, blue, 'L'), c(2, copper, 'Q');
  b.set_geometry(grid_b_one);
  constexpr std::array steps{ContractStep{"bcBC", "QQ.."},
                             ContractStep{"S", "QQ..", grid_c_full, "S..."},
                             ContractStep{"S", "S..."},
                             ContractStep{"S", "S...", grid_c_full, {}, true}};
  constexpr std::string_view alpha{
      "draw_image: ansi_rgb refuses translucent RGBA"};
  constexpr std::array warnings{alpha, alpha, std::string_view{"refused"}};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 0, 0, warnings);
}

TEST_CASE("Default fill in either phase leaves the same collected winner",
          "[accepted-display][accepted-fill]") {
  const bool fill_before_last_collect = GENERATE(false, true);
  ContractLeaf b(1, grid_blue, 'L'), c(2, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  const std::string_view calls = fill_before_last_collect ? "bBc-C" : "bBcC-";
  const std::array steps{ContractStep{"bBcCS", "CC.."},
                         ContractStep{calls, "CC.."},
                         ContractStep{calls, "CC..", grid_c_full, {}, true}};
  run_contract_grid(steps, b, c, {0, 0, 2, 1}, 1, 1);
}

TEST_CASE("Losing a clean upper replay exposes the lower raster only on its "
          "damaged cell",
          "[accepted-display][accepted-replay-loss]") {
  ContractLeaf lower(2, grid_blue, 'L'), upper(2, grid_copper, 'Q');
  lower.set_geometry(grid_c_full);
  ScrollPixelApp app;
  ContractGrid display;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&upper, {0, 0, 2, 1}}}));
  app.outer.set_geometry(grid_c_full);
  app.paint = [&](Screen& screen, int frame) {
    if (frame == 1) upper.payload = GridPayload::Null;
    lower.draw(screen);
    app.outer.draw(screen);
    app.collect(lower);
    REQUIRE(std::as_const(screen).at(2, 1) == Cell{});
    app.collect(app.outer);
    REQUIRE(std::as_const(screen).at(3, 1) == Cell{});
    if (frame != 0) screen.write_text(2, 1, "S", ansi_fg, ansi_bg, ansi_style);
    screen.write_text(8, 1, "M", ansi_fg, ansi_bg);
  };
  app.set_frame_observer([&](const FrameObservation& observed) {
    REQUIRE(observed.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    const auto& wire = app.sink.writes.back();
    display.feed(wire);
    std::cout << "REPLAY frame=" << app.frame - 1
              << " display=" << display.row(1) << " b=" << lower.borrows << '/'
              << lower.acks << " c=" << upper.borrows << '/' << upper.acks
              << " bytes=" << wire.size() << " hex=" << grid_hex(wire) << '\n';
    check_grid(display, app.frame == 1 ? "CC.." : "BC..");
    if (app.frame == 3) CHECK(wire.empty());
  });
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  app.run(3, std::move(driver));
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().message ==
        "ScrollView pixel region: ANSI repair payload is unavailable");
  CHECK(lower.borrows == 2);
  CHECK(upper.borrows ==
        3); // A live failed borrow may be retried without wire.
  CHECK(lower.acks == 1);
  CHECK(upper.acks == 1);
}

// D1 independent check. Cover the lower left blue raster with the copper image.
// Replace only the right pixel of an opaque two-cell copper image.
TEST_CASE("A refused dirty overlap keeps rev 31 until an accepted rev 42 retry",
          "[display-independent]") {
  ContractLeaf lower(1, grid_blue, 'L'), upper(2, grid_copper, 'Q');
  lower.set_geometry(grid_b_one);
  ScrollPixelApp app;
  ContractGrid display;
  constexpr Rect slot{0, 0, 2, 1};
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&upper, slot}}));
  app.outer.set_geometry(grid_c_full);
  app.paint = [&](Screen& screen, int n) {
    if (n == 1) {
      REQUIRE(upper.acks == 1);
      REQUIRE(upper.last_revision == 31);
      REQUIRE_FALSE(upper.state.content_dirty);
      auto pixels = upper.art.pixels();
      REQUIRE(pixels.size() == 4);
      pixels[1] = grid_blue;
      pixels[3] = grid_blue;
      upper.state.content_dirty = true;
      upper.state.content_revision = 42;
    }
    if (n == 2) {
      REQUIRE(upper.state.content_dirty);
      REQUIRE(upper.acks == 1);
      REQUIRE(upper.last_revision == 31);
    }
    app.sink.refuse = n == 1;
    if (n < 4) {
      lower.draw(screen);
      app.outer.draw(screen);
      app.collect(lower);
      REQUIRE(std::as_const(screen).at(2, 1) == Cell{});
      app.collect(app.outer);
      REQUIRE(std::as_const(screen).at(3, 1) == Cell{});
    }
    screen.write_text(8, 1, "M", ansi_fg, ansi_bg);
  };
  app.set_frame_observer([&](const FrameObservation& observation) {
    const int n = app.frame - 1;
    CAPTURE(n);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    const auto& wire = app.sink.writes.back();
    const bool accepted = n != 1;
    REQUIRE(app.sink.accepted.back() == accepted);
    REQUIRE(observation.output_accepted == accepted);
    auto proposed = display;
    proposed.feed(wire);
    if (accepted) display = proposed;
    std::cout << "DIRTY frame=" << n << " accepted=" << accepted
              << " display=" << display.row(1)
              << " attempted=" << proposed.row(1) << " lower=" << lower.borrows
              << '/' << lower.acks << " upper=" << upper.borrows << '/'
              << upper.acks << " dirty=" << upper.state.content_dirty
              << " revision=" << upper.last_revision << " bytes=" << wire.size()
              << " hex=" << grid_hex(wire) << '\n';
    check_grid(display, n < 2 ? "CC.." : n < 4 ? "CB.." : "....");
    if (!accepted) check_grid(proposed, "CB..");
    REQUIRE(lower.acks == 1);
    REQUIRE(upper.acks == (n < 2 ? 1 : 2));
    REQUIRE(upper.last_revision == (n < 2 ? 31U : 42U));
    REQUIRE(upper.last_ack == slot);
    REQUIRE(upper.state.content_dirty == !accepted);
    if (n == 3 || n == 5) REQUIRE(wire.empty());
  });
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  app.run(6, std::move(driver));
  REQUIRE(app.errors.size() == 1);
  REQUIRE(app.errors.front().severity == Severity::Warning);
  REQUIRE(app.errors.front().message == "refused");
}

// Scratch-only suffix for the logical Screen restored after ANSI image refusal.
TEST_CASE("ANSI refusal restores logical cells even on a quiet repeat",
          "[logical-screen-restore]") {
  constexpr Rect slot{0, 0, 4, 1};
  constexpr Rect viewport{2, 1, 4, 1};
  constexpr std::string_view wide{"界\xCC\x81"};
  constexpr std::string_view continuation{"\0", 1};
  constexpr int image_id = 17;
  ContractLeaf leaf(slot.w, Pixel{12, 34, 56, 127}, 'Q');
  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&leaf, slot}}));
  app.outer.set_geometry(viewport);
  const Screen* logical = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    logical = &screen;
    screen.write_text(8, 1, "M", ansi_fg, ansi_bg);
    if (frame >= 2) return;
    app.outer.draw(screen);
    const Cell blank;
    screen.fill_rect(5, 1, 1, 1, blank.fg, blank.bg, blank.attrs);
    REQUIRE(screen.write_text(2, 1, wide, ansi_fg, ansi_bg, ansi_style) == 2);
    screen.at(2, 1).image_id = image_id;
    screen.fill_rect(4, 1, 1, 1, ansi_fg, ansi_bg, ansi_style);
    REQUIRE(screen.text_at(2, 1) == wide);
    REQUIRE(screen.text_at(3, 1) == continuation);
    app.collect(app.outer);
    for (int x = 2; x <= 5; ++x) {
      REQUIRE(std::as_const(screen).at(x, 1) == Cell{});
      REQUIRE(screen.text_at(x, 1).empty());
    }
  };

  ContractGrid display;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    REQUIRE(logical);
    REQUIRE(observed.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
    REQUIRE(app.sink.accepted.back());
    const auto& wire = app.sink.writes.back();
    if (frame < 2) {
      CHECK(logical->text_at(2, 1) == wide);
      CHECK(logical->text_at(3, 1) == continuation);
      CHECK(logical->text_at(4, 1).empty());
      CHECK(logical->at(2, 1).image_id == image_id);
      for (int x = 2; x <= 4; ++x) {
        const auto& cell = logical->at(x, 1);
        CHECK(cell.fg == ansi_fg);
        CHECK(cell.bg == ansi_bg);
        CHECK(cell.attrs == ansi_style);
      }
    } else {
      for (int x = 2; x <= 4; ++x)
        CHECK(logical->at(x, 1) == Cell{});
    }
    CHECK(logical->at(5, 1) == Cell{});
    CHECK(leaf.borrows == (frame == 0 ? 1 : 2));
    CHECK(leaf.acks == 0);

    // The sealed decoder knows the wide base. Verify the complete grapheme
    // in the original bytes before adapting its representation for decoding.
    std::string decoded = wire;
    if (frame == 0) {
      const auto at = decoded.find(wide);
      REQUIRE(at != std::string::npos);
      decoded.replace(at, wide.size(), coverage_wide);
    }
    const auto writes = display.feed(decoded);
    check_grid(display, frame < 2 ? "[].." : "....");
    if (frame == 2) CHECK(writes == "2.3.4.");
    if (frame == 1 || frame == 3) CHECK(wire.empty());
  });

  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  app.run(4, std::move(driver));
}

TEST_CASE("ScrollView keeps an undamaged ANSI raster through the first late "
          "default fill",
          "[scrollview][pixels][ansi-intact-first-fill]") {
  constexpr Rect lower_cell{2, 1, 1, 1};
  constexpr Rect narrow_upper{3, 1, 1, 1};
  constexpr int sentinel_x = 9;
  constexpr int sentinel_y = 5;
  constexpr int frame_count = 3;

  UnavailableAnsiLeaf lower;
  lower.set_geometry(lower_cell);
  AnsiCoverageLeaf upper(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  upper.state.content_revision = 8; // Select the translucent payload.
  ScrollPixelApp app;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&upper, ansi_producer}}));

  const Screen* projected = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    CAPTURE(frame);
    projected = &screen;
    const Screen& cells = screen;
    REQUIRE(lower.available);
    REQUIRE(lower.state.mode == PixelRegionMode::Persistent);
    REQUIRE(lower.state.content_dirty == (frame == 0));
    lower.draw(screen);
    REQUIRE(cells.text_at(2, 1) == "L");
    app.collect(lower);
    REQUIRE(cells.at(2, 1) == Cell{});

    const Rect viewport = frame == 0 ? narrow_upper : ansi_full;
    app.outer.set_geometry(viewport);
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(cells.text_at(3, 1) == "Q");
    if (frame == 0)
      REQUIRE(cells.at(2, 1) == Cell{});
    else
      REQUIRE(cells.text_at(2, 1) == "Q");
    app.collect(app.outer);
    REQUIRE(cells.at(2, 1) == Cell{});
    if (frame == 0) {
      REQUIRE(cells.text_at(3, 1) == "Q");
    } else {
      REQUIRE(cells.at(3, 1) == Cell{});
      const Cell blank;
      screen.fill_rect(2, 1, 1, 1, blank.fg, blank.bg, blank.attrs);
      REQUIRE(cells.at(2, 1) == blank);
    }
    screen.write_text(sentinel_x, sentinel_y, frame == 0 ? "M" : "N", ansi_fg,
                      ansi_bg);
  };

  tfsupport::TerminalGrid grid(12, 8);
  int observed_frames = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    REQUIRE(frame == observed_frames);
    ++observed_frames;
    const auto& wire = coverage_frame(app, grid, observed);
    REQUIRE(projected);

    CHECK(projected->at(2, 1) == Cell{});
    CHECK(projected->text_at(2, 1).empty());
    check_ansi_raster(grid, 2, 0x1d89d3);
    check_ansi_authored(*projected, grid, 3, "Q");
    const auto& neighbor = projected->at(3, 1);
    CHECK(neighbor.fg == ansi_fg);
    CHECK(neighbor.bg == ansi_bg);
    CHECK(neighbor.attrs == ansi_style);
    CHECK(grid.at(sentinel_x, sentinel_y).text == (frame == 0 ? "M" : "N"));

    CHECK(lower.borrows == 1);
    CHECK(lower.acknowledgements == 1);
    CHECK_FALSE(lower.state.content_dirty);
    REQUIRE(upper.borrows.size() == static_cast<std::size_t>(frame));
    if (frame > 0)
      CHECK(upper.borrows.back() == std::pair{ansi_producer, Extent{2, 2}});
    CHECK(upper.acknowledgements.empty());
    CHECK(upper.state.content_dirty);
    // Each new refusal cause is delivered on the following frame.
    CHECK(app.errors.size() == static_cast<std::size_t>(frame));

    // In the guarded grammar, ASCII is the only other cell-writing token.
    // A retained block with no block bytes rules out any write at (2,1).
    if (frame > 0) CHECK(wire.find(ansi_block) == std::string::npos);
    if (frame == 1) CHECK_FALSE(wire.empty());
    if (frame == 2) CHECK(wire.empty());
  });
  app.run(frame_count, std::make_unique<AnsiRgbDriver>());
  CHECK(app.frame == frame_count);
  CHECK(observed_frames == frame_count);
  CHECK(app.sink.writes.size() == static_cast<std::size_t>(frame_count));
  REQUIRE(app.errors.size() == 2);
  CHECK(app.errors[0].severity == Severity::Warning);
  CHECK(app.errors[0].source == "app");
  CHECK(app.errors[0].message ==
        "ScrollView pixel region: driver cannot honour the image placement");
  CHECK(app.errors[1].severity == Severity::Warning);
  CHECK(app.errors[1].source == "ansi_rgb");
  CHECK(app.errors[1].message ==
        "draw_image: ansi_rgb refuses translucent RGBA");
}

TEST_CASE("ScrollView's equal late fill supersedes the refused ANSI fallback",
          "[scrollview][pixels][ansi-fill-witness]") {
  const bool apply_late_fill = GENERATE(false, true);
  CAPTURE(apply_late_fill);
  constexpr Rect narrow_upper{3, 1, 1, 1};
  constexpr int sentinel_x = 9;
  constexpr int sentinel_y = 5;
  constexpr int frame_count = 3;
  const Cell blank;

  AnsiCoverageLeaf upper(tfsupport::solid(2, 2, Pixel{12, 34, 56, 255}));
  upper.state.content_revision = 8; // Select the translucent payload.
  ScrollPixelApp app;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&upper, ansi_producer}}));

  const Screen* projected = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    CAPTURE(frame);
    projected = &screen;
    const Screen& cells = screen;
    const Rect viewport = frame == 0 ? narrow_upper : ansi_full;
    app.outer.set_geometry(viewport);
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(cells.text_at(3, 1) == "Q");
    if (frame == 0) {
      REQUIRE(cells.at(2, 1) == blank);
    } else {
      REQUIRE(cells.text_at(2, 1) == "Q");
    }

    app.collect(app.outer);
    REQUIRE(cells.at(2, 1) == blank);
    if (frame == 0) {
      REQUIRE(cells.text_at(3, 1) == "Q");
    } else {
      REQUIRE(cells.at(3, 1) == blank);
      if (apply_late_fill) {
        // Suppress only this call for the omission check.
        screen.fill_rect(2, 1, 1, 1, blank.fg, blank.bg, blank.attrs);
      }
      REQUIRE(cells.at(2, 1) == blank);
    }
    screen.write_text(sentinel_x, sentinel_y, frame == 0 ? "M" : "N", ansi_fg,
                      ansi_bg);
  };

  tfsupport::TerminalGrid grid(12, 8);
  int observed_frames = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    REQUIRE(frame == observed_frames);
    ++observed_frames;
    const auto& wire = coverage_frame(app, grid, observed);
    REQUIRE(projected);
    CHECK(wire.find(ansi_block) == std::string::npos);

    const auto check_authored = [&](int x) {
      check_ansi_authored(*projected, grid, x, "Q");
      const auto& cell = projected->at(x, 1);
      CHECK(cell.fg == ansi_fg);
      CHECK(cell.bg == ansi_bg);
      CHECK(cell.attrs == ansi_style);
    };
    if (frame == 0 || apply_late_fill) {
      CHECK(projected->at(2, 1) == blank);
      check_ansi_blank(*projected, grid, 2);
    } else {
      check_authored(2);
    }
    check_authored(3);
    const std::string_view sentinel = frame == 0 ? "M" : "N";
    CHECK(projected->text_at(sentinel_x, sentinel_y) == sentinel);
    CHECK(grid.at(sentinel_x, sentinel_y).text == sentinel);

    REQUIRE(upper.borrows.size() == static_cast<std::size_t>(frame));
    if (frame > 0)
      CHECK(upper.borrows.back() == std::pair{ansi_producer, Extent{2, 2}});
    CHECK(upper.acknowledgements.empty());
    CHECK(upper.state.content_dirty);
    // The observer sees warnings delivered at the start of this frame.
    CHECK(app.errors.size() == static_cast<std::size_t>(frame));
  });

  app.run(frame_count, std::make_unique<AnsiRgbDriver>());
  CHECK(app.frame == frame_count);
  CHECK(observed_frames == frame_count);
  CHECK(app.sink.writes.size() == static_cast<std::size_t>(frame_count));
  REQUIRE(app.errors.size() == 2);
  CHECK(app.errors[0].severity == Severity::Warning);
  CHECK(app.errors[0].source == "app");
  CHECK(app.errors[0].message ==
        "ScrollView pixel region: driver cannot honour the image placement");
  CHECK(app.errors[1].severity == Severity::Warning);
  CHECK(app.errors[1].source == "ansi_rgb");
  CHECK(app.errors[1].message ==
        "draw_image: ansi_rgb refuses translucent RGBA");
}

// Append to test/90scrollview/pixels.cpp to use its existing App and ANSI
// helpers.
TEST_CASE(
    "Late Screen shrink and regrow restores only saved cells in the overlap",
    "[scrollview][pixels][ansi-late-resize]") {
  const bool resize = GENERATE(false, true);
  CAPTURE(resize);
  constexpr int kept = 1;
  constexpr int discarded = 2;
  const Cell blank;
  AnsiCoverageLeaf upper(tfsupport::solid(2, 2, grid_copper));
  upper.state.content_revision = 8; // Submit the translucent payload.
  ScrollPixelApp app;
  app.outer.set_geometry({kept, 1, 2, 1});
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&upper, ansi_producer}}));

  const Screen* logical = nullptr;
  Cell kept_text, discarded_text;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) return; // The next input pump delivers the warning.
    REQUIRE(screen.cols() == grid_cols);
    REQUIRE(screen.rows() == grid_rows);
    logical = &screen;
    const Screen& cells = screen;
    app.outer.draw(screen);
    screen.write_text(kept, 1, "L", ansi_fg, ansi_bg, ansi_style);
    REQUIRE(cells.text_at(kept, 1) == "L");
    REQUIRE(cells.text_at(discarded, 1) == "Q");
    kept_text = cells.at(kept, 1);
    discarded_text = cells.at(discarded, 1);

    app.collect(app.outer);
    REQUIRE(cells.at(kept, 1) == blank);
    REQUIRE(cells.at(discarded, 1) == blank);
    if (resize) {
      screen.resize(2, grid_rows);
      REQUIRE(cells.cols() == 2);
      REQUIRE(cells.at(kept, 1) == blank);
      screen.resize(grid_cols, grid_rows);
      REQUIRE(cells.at(discarded, 1) == blank);
    }
  };

  tfsupport::TerminalGrid grid(grid_cols, grid_rows);
  int observed_frames = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    ++observed_frames;
    const auto& wire = coverage_frame(app, grid, observed);
    REQUIRE(logical);
    CHECK(logical->cols() == grid_cols);
    CHECK(logical->rows() == grid_rows);
    CHECK(wire.find(ansi_block) == std::string::npos);
    if (app.frame == 2) {
      check_ansi_blank(*logical, grid, kept);
      check_ansi_blank(*logical, grid, discarded);
      return;
    }
    check_ansi_authored(*logical, grid, kept, "L");
    CHECK(logical->at(kept, 1) == kept_text);
    if (resize) {
      CHECK(logical->at(discarded, 1) == blank);
      check_ansi_blank(*logical, grid, discarded);
    } else {
      CHECK(logical->at(discarded, 1) == discarded_text);
      check_ansi_authored(*logical, grid, discarded, "Q");
    }
  });
  app.run(2, std::make_unique<AnsiRgbDriver>());
  CHECK(app.frame == 2);
  CHECK(observed_frames == 2);
  CHECK(upper.borrows ==
        std::vector<std::pair<Rect, Extent>>{{ansi_producer, {2, 2}}});
  CHECK(upper.acknowledgements.empty());
  CHECK(upper.state.content_dirty);
  REQUIRE(app.errors.size() == 1);
  CHECK(app.errors.front().severity == Severity::Warning);
  CHECK(app.errors.front().source == "ansi_rgb");
  CHECK(app.errors.front().message ==
        "draw_image: ansi_rgb refuses translucent RGBA");
}

// Append to test/90scrollview/pixels.cpp to use its existing App and ANSI
// helpers.
TEST_CASE("Clean ANSI Exact distinguishes clipped padding from clipped pixels",
          "[scrollview][pixels][ansi-exact-footprint-transition]") {
  enum class Clip { Padding, Partial, Disjoint };
  const auto clip = GENERATE(Clip::Padding, Clip::Partial, Clip::Disjoint);
  CAPTURE(clip);
  constexpr Rect slot{0, 0, 3, 1};
  constexpr Rect full{2, 1, 3, 1};
  const Rect narrowed = clip == Clip::Padding   ? Rect{2, 1, 2, 1}
                        : clip == Clip::Partial ? Rect{2, 1, 1, 1}
                                                : Rect{-2, 1, 3, 1};
  const Cell blank;
  ContractLeaf leaf(2, grid_copper, 'Q');
  // Two occupied columns, each with different upper and lower colors.
  leaf.art.pixels()[1] = grid_blue;
  leaf.art.pixels()[2] = grid_blue;
  leaf.placement.fit = PlacementFit::Exact;

  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&leaf, slot}}));
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  REQUIRE(driver->reported_cell_pixel_size() == Extent{1, 2});
  REQUIRE(driver->preferred_pixel_extent({0, 0, 1, 1}) == Extent{1, 2});
  REQUIRE(driver->supports_image_placement(leaf.placement));
  auto cropped = leaf.placement;
  cropped.source = PixelRect{0, 0, 1, 2};
  REQUIRE_FALSE(driver->supports_image_placement(cropped));

  const Screen* logical = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    logical = &screen;
    app.outer.set_geometry(frame == 0 ? full : narrowed);
    app.outer.draw(screen);
    const bool disjoint = frame != 0 && clip == Clip::Disjoint;
    REQUIRE(app.outer.viewport_rect() ==
            (disjoint ? Rect{0, 1, 1, 1} : app.outer.rect()));
    REQUIRE(leaf.rect() == (disjoint ? Rect{-2, 0, 3, 1} : slot));
    REQUIRE(screen.text_at(disjoint ? 0 : 2, 1) == "Q");
    if (frame != 0) {
      REQUIRE(leaf.acks == 1);
      REQUIRE_FALSE(leaf.state.content_dirty);
    }
    app.collect(app.outer);
  };

  tfsupport::TerminalGrid grid(grid_cols, grid_rows);
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = app.frame - 1;
    CAPTURE(frame);
    const auto& wire = coverage_frame(app, grid, observed);
    REQUIRE(logical);
    if (frame == 0 || clip == Clip::Padding) {
      CHECK(logical->at(2, 1) == blank);
      CHECK(logical->at(3, 1) == blank);
      CHECK(grid.at(2, 1).text == ansi_block);
      CHECK(grid.at(2, 1).fg == 0x0c2238);
      CHECK(grid.at(2, 1).bg == 0x1d89d3);
      CHECK(grid.at(2, 1).attrs == Attr{});
      CHECK(grid.at(3, 1).text == ansi_block);
      CHECK(grid.at(3, 1).fg == 0x1d89d3);
      CHECK(grid.at(3, 1).bg == 0x0c2238);
      CHECK(grid.at(3, 1).attrs == Attr{});
    } else if (clip == Clip::Partial) {
      check_ansi_authored(*logical, grid, 2, "Q");
      check_ansi_blank(*logical, grid, 3);
    } else {
      check_ansi_authored(*logical, grid, 0, "Q");
      check_ansi_blank(*logical, grid, 2);
      check_ansi_blank(*logical, grid, 3);
    }
    if (frame == 0) {
      check_ansi_authored(*logical, grid, 4, "Q");
    } else {
      CHECK(logical->at(4, 1) == blank);
      check_ansi_blank(*logical, grid, 4);
      CHECK(wire.find(ansi_block) == std::string::npos);
    }
    if (frame == 2) CHECK(wire.empty());
    CHECK(leaf.queries == 1);
    CHECK(leaf.borrows == 1);
    CHECK(leaf.acks == 1);
    CHECK(leaf.last_ack == slot);
    CHECK(leaf.last_revision == 31);
    CHECK(leaf.state.content_revision == 31);
    CHECK_FALSE(leaf.state.content_dirty);
    check_crop_warnings(app, frame == 2 && clip == Clip::Partial ? "P" : "");
  });

  app.run(3, std::move(driver));
  CHECK(app.frame == 3);
  check_crop_warnings(app, clip == Clip::Partial ? "P" : "");
}

TEST_CASE("Withdrawal controls isolate changes to collection and late fill",
          "[transition-control]") {
  const bool keep = GENERATE(false, true);
  CAPTURE(keep);
  ContractLeaf b(1, grid_copper, 'L'), c(1, grid_copper, 'Q');
  b.set_geometry(grid_b_one);
  constexpr Rect right{3, 1, 1, 1};
  const std::string_view sequence = keep ? "bBcC-" : "bcC";
  const std::string_view result = keep ? "CC.." : "LC..";
  const std::array steps{ContractStep{"bBcC", "CC..", right},
                         ContractStep{sequence, result, right},
                         ContractStep{sequence, result, right, {}, true}};
  run_contract_grid(steps, b, c, {0, 0, 1, 1}, 1, 1);
}

// Append to test/90scrollview/pixels.cpp after its existing fixtures.
TEST_CASE("Late Screen resize preserves the surviving authored wide cells",
          "[scrollview][pixels][ansi-late-wide-resize]") {
  enum class Transition {
    None,
    Clip,
    Recollect,
    Reclip,
    Rows,
    ZeroCols,
    ZeroRows
  };
  const auto transition =
      GENERATE(Transition::None, Transition::Clip, Transition::Recollect,
               Transition::Reclip, Transition::Rows, Transition::ZeroCols,
               Transition::ZeroRows);
  CAPTURE(static_cast<int>(transition));
  const bool recollect =
      transition == Transition::Recollect || transition == Transition::Reclip;
  constexpr Rect first_slot{0, 0, 8, 1};
  constexpr Rect later_slot{0, 0, 4, 1};
  constexpr Pixel translucent{12, 34, 56, 127};
  constexpr std::string_view continuation{"\0", 1};
  const Cell blank;
  ContractLeaf first(first_slot.w, translucent, 'Q');
  ContractLeaf later(later_slot.w, translucent, 'Q');
  ScrollView late_view;
  ScrollPixelApp app;
  app.outer.set_geometry({1, 1, first_slot.w, 1});
  late_view.set_geometry({5, 1, later_slot.w, 1});
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&first, first_slot}}));
  REQUIRE(late_view.set_items(std::array{ScrollViewItem{&later, later_slot}}));

  Screen expected(grid_cols, grid_rows);
  const Screen* logical = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    logical = &screen;
    if (frame != 0) {
      expected.clear();
      return;
    }
    REQUIRE(screen.cols() == grid_cols);
    REQUIRE(screen.rows() == grid_rows);
    // Keep the two layouts current for collection at their original size.
    if (recollect) late_view.draw(screen);
    app.outer.draw(screen);
    for (Screen* target : {&screen, &expected}) {
      REQUIRE(target->write_text(0, 0, "S", ansi_fg, ansi_bg, ansi_style) == 1);
      REQUIRE(target->write_text(1, 1, "A界B界QZ", ansi_fg, ansi_bg,
                                 ansi_style) == first_slot.w);
    }
    const Screen& live = screen;
    REQUIRE(live.text_at(2, 1) == coverage_wide);
    REQUIRE(live.text_at(3, 1) == continuation);
    REQUIRE(live.text_at(5, 1) == coverage_wide);
    REQUIRE(live.text_at(6, 1) == continuation);
    app.collect(app.outer);
    for (int x = 1; x <= 8; ++x)
      REQUIRE(live.at(x, 1) == blank);

    // The oracle performs the same Screen operations without speculative
    // clears.
    const auto shrink_and_grow = [&](int cols, int rows) {
      for (Screen* target : {&screen, &expected}) {
        target->resize(cols, rows);
        target->resize(grid_cols, grid_rows);
      }
    };
    switch (transition) {
      case Transition::None: break;
      case Transition::Clip:
      case Transition::Recollect:
      case Transition::Reclip:
        shrink_and_grow(6, grid_rows);
        REQUIRE(expected.text_at(5, 1) == " ");
        REQUIRE(live.at(5, 1) == blank);
        REQUIRE(live.at(6, 1) == blank);
        break;
      case Transition::Rows: shrink_and_grow(grid_cols, 1); break;
      case Transition::ZeroCols: shrink_and_grow(0, grid_rows); break;
      case Transition::ZeroRows: shrink_and_grow(grid_cols, 0); break;
    }

    if (recollect) {
      for (Screen* target : {&screen, &expected}) {
        REQUIRE(target->write_text(6, 1, coverage_wide, ansi_fg, ansi_bg,
                                   ansi_style) == 2);
        REQUIRE(target->write_text(8, 1, "X", ansi_fg, ansi_bg, ansi_style) ==
                1);
      }
      app.collect(late_view);
      for (int x = 5; x <= 8; ++x)
        REQUIRE(live.at(x, 1) == blank);
      if (transition == Transition::Reclip) shrink_and_grow(7, grid_rows);
      for (Screen* target : {&screen, &expected}) {
        target->fill_rect(5, 1, 1, 1, blank.fg, blank.bg, blank.attrs);
        if (transition == Transition::Reclip) {
          REQUIRE(target->write_text(8, 1, "R", ansi_fg, ansi_bg, ansi_style) ==
                  1);
        } else {
          target->fill_rect(8, 1, 1, 1, blank.fg, blank.bg, blank.attrs);
        }
      }
    }
  };

  const auto rgb = [](Rgb color) {
    return (static_cast<int>(color.r) << 16) |
           (static_cast<int>(color.g) << 8) | color.b;
  };
  ContractGrid terminal;
  int observations = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    ++observations;
    REQUIRE(logical);
    REQUIRE(logical->cols() == grid_cols);
    REQUIRE(logical->rows() == grid_rows);
    REQUIRE(observed.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(observations));
    REQUIRE(app.sink.accepted.back());
    const auto& wire = app.sink.writes.back();
    CHECK(wire.find(ansi_block) == std::string::npos);
    terminal.feed(wire);
    const Screen& oracle = expected;
    for (int y = 0; y < grid_rows; ++y) {
      for (int x = 0; x < grid_cols; ++x) {
        CAPTURE(observations, x, y);
        const auto& cell = oracle.at(x, y);
        const auto text = oracle.text_at(x, y);
        const auto& physical = terminal.cells[y][x];
        char mark = '.';
        if (text == coverage_wide)
          mark = '[';
        else if (text == continuation)
          mark = ']';
        else if (!text.empty() && text != " ")
          mark = text.front();
        CHECK(logical->at(x, y) == cell);
        CHECK(logical->text_at(x, y) == text);
        CHECK(physical.mark == mark);
        CHECK(physical.fg == rgb(cell.fg));
        CHECK(physical.bg == rgb(cell.bg));
        CHECK(physical.style == (cell.attrs == ansi_style ? 3 : 0));
      }
    }
  });
  app.run(2, std::make_unique<AnsiRgbDriver>());
  CHECK(observations == 2);
  CHECK(first.borrows == 1);
  CHECK(later.borrows == (recollect ? 1 : 0));
  CHECK(first.acks == 0);
  CHECK(later.acks == 0);
  CHECK(first.state.content_dirty);
  REQUIRE(app.errors.size() == (recollect ? 2u : 1u));
  for (const auto& error : app.errors) {
    CHECK(error.severity == Severity::Warning);
    CHECK(error.source == "ansi_rgb");
    CHECK(error.message == "draw_image: ansi_rgb refuses translucent RGBA");
  }
}

// Append after wide-resize.cpp in the isolated ScrollView diagnostic.
TEST_CASE("Kitty pin refusal repairs the authored wide pair across late resize",
          "[scrollview][pixels][kitty-late-wide-resize]") {
  const bool clip = GENERATE(false, true);
  CAPTURE(clip);
  constexpr Rect viewport{1, 1, 2, 1};
  constexpr Rect producer{0, 0, 2, 1};
  constexpr std::string_view continuation{"\0", 1};
  const Cell blank;

  ScrollPixelApp app;
  app.plate.art = tfsupport::solid(2, 1, Pixel{100, 60, 30, 255});
  app.outer.set_geometry(viewport);
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&app.plate, producer}}));
  auto selected = std::make_unique<KittyDriver>();
  const auto& kitty = *selected;
  const auto capacity = kitty.max_pinned_images();
  REQUIRE(capacity > 0);

  const auto check_style = [](const Cell& cell) {
    CHECK(cell.fg == ansi_fg);
    CHECK(cell.bg == ansi_bg);
    CHECK(cell.attrs == ansi_style);
  };
  const auto require_blank = [&](const Screen& screen, int x) {
    CAPTURE(x);
    REQUIRE(screen.at(x, 1) == blank);
    REQUIRE(screen.text_at(x, 1).empty());
  };

  const Screen* live = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    if (frame != 0) {
      REQUIRE(app.errors.size() == 1); // Delivered by the next input pump.
      return;
    }
    REQUIRE(screen.cols() == grid_cols);
    REQUIRE(screen.rows() == grid_rows);
    app.reserve_pins();
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() == viewport);
    REQUIRE(screen.write_text(1, 1, coverage_wide, ansi_fg, ansi_bg,
                              ansi_style) == 2);
    live = &screen;
    REQUIRE(live->text_at(1, 1) == coverage_wide);
    REQUIRE(live->text_at(2, 1) == continuation);
    check_style(live->at(1, 1));
    check_style(live->at(2, 1));

    app.collect(app.outer);
    require_blank(*live, 1);
    require_blank(*live, 2);
    if (clip) {
      screen.resize(2, grid_rows);
      REQUIRE(live->cols() == 2);
      require_blank(*live, 1);
      screen.resize(grid_cols, grid_rows);
      REQUIRE(live->cols() == grid_cols);
      require_blank(*live, 1);
      require_blank(*live, 2);
    }
  };

  int observed = 0;
  app.set_frame_observer([&](const FrameObservation& observation) {
    const int frame = observed++;
    REQUIRE(observation.output_accepted);
    REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(frame + 1));
    REQUIRE(app.sink.accepted.back());
    if (frame != 0) return;

    REQUIRE(app.errors.empty());
    REQUIRE(live);
    REQUIRE(live->cols() == grid_cols);
    REQUIRE(live->rows() == grid_rows);
    CHECK(live->text_at(1, 1) ==
          (clip ? std::string_view{" "} : coverage_wide));
    check_style(live->at(1, 1));
    if (clip) {
      CHECK(live->at(2, 1) == blank);
      CHECK(live->text_at(2, 1).empty());
    } else {
      CHECK(live->text_at(2, 1) == continuation);
      check_style(live->at(2, 1));
    }

    const auto resident = kitty.residency();
    CHECK(resident.pinned_images == capacity);
    CHECK(resident.region_images == 0);
    CHECK(resident.source_payload_bytes == capacity * 4u);
    CHECK(app.plate.submissions.empty());
    CHECK(app.plate.state.content_dirty);

    const auto& wire = app.sink.writes.back();
    std::string_view text_wire{wire};
    // Every allowed APC is a complete, single-chunk data-only reservation.
    // PFqM/w== is the fixed RGBA pixel {60, 90, 140, 255} in first_art.
    for (std::size_t left = capacity; left > 0; --left) {
      const auto id = KittyDriver::kFirstPinnedImageId + left - 1;
      const std::string reservation =
          "\033_Ga=t,t=d,f=32,i=" + std::to_string(id) +
          ",s=1,v=1,m=0,q=2;PFqM/w==\033\\";
      CAPTURE(id);
      REQUIRE(text_wire.starts_with(reservation));
      text_wire.remove_prefix(reservation.size());
    }
    CHECK(observation.bytes.total() == wire.size());
    CHECK(observation.bytes.image_transmit == wire.size() - text_wire.size());
    CHECK(observation.bytes.image_edit == 0);

    // Exact text transcript for this fresh headless Kitty driver.
    // CUP starts each cleared row and the repair begins at row 2, column 2.
    std::string clear;
    for (int row = 1; row <= grid_rows; ++row) {
      clear += "\033[" + std::to_string(row) + ";1H";
      if (row == 1) clear += "\033[0m\033[38;2;224;224;240m\033[48;2;10;10;20m";
      clear.append(grid_cols, ' ');
    }
    REQUIRE(text_wire.starts_with(clear));
    const auto repair = text_wire.substr(clear.size());
    const std::string rendition =
        "\033[2;2H\033[0m\033[3m\033[4m\033[38;2;13;87;142m\033[48;2;41;22;99m";
    const auto whole = rendition + std::string{coverage_wide};
    const auto padded = rendition + " ";
    CHECK(repair == (clip ? padded : whole));
    // Admit both valid repairs and a missing repair for display diagnostics.
    // Any extra control, placement or printable byte fails before projection.
    REQUIRE((repair == whole || repair == padded || repair.empty()));

    ContractGrid display;
    display.feed(text_wire);
    CHECK(display.y == 1);
    CHECK(display.x == (clip ? 2 : 3));
    const auto& lead = display.cells[1][1];
    const auto& tail = display.cells[1][2];
    CHECK(lead.mark == (clip ? '.' : '['));
    CHECK(lead.fg == 0x0d578e);
    CHECK(lead.bg == 0x291663);
    CHECK(lead.style == 3); // Italic and underline in ContractGrid.
    CHECK(tail.mark == (clip ? '.' : ']'));
    CHECK(tail.fg == (clip ? 0xe0e0f0 : 0x0d578e));
    CHECK(tail.bg == (clip ? 0x0a0a14 : 0x291663));
    CHECK(tail.style == (clip ? 0 : 3));
  });
  app.run(2, std::move(selected));

  CHECK(observed == 2);
  CHECK(app.plate.borrows.size() == 1);
  REQUIRE_FALSE(app.plate.borrows.empty());
  CHECK(app.plate.borrows.front().first == producer);
  CHECK(app.plate.submissions.empty());
  REQUIRE(app.errors.size() == 1);
  const auto& error = app.errors.front();
  CHECK(error.severity == Severity::Warning);
  CHECK(error.source == "kitty");
  CHECK(error.message ==
        "pin_image: all " + std::to_string(capacity) +
            " application-resident ids are unavailable -- "
            "the shared capacity reported by max_pinned_images() is full; "
            "release an image or wait for quarantined late replies");
}

// Append to test/90scrollview/pixels.cpp after the existing diagnostic
// suffixes.
TEST_CASE(
    "The next input pump observes warnings from the final ANSI Exact repeat",
    "[scrollview][pixels][ansi-exact-event-drain]") {
  constexpr Rect slot{0, 0, 3, 1};
  constexpr Rect full{2, 1, 3, 1};
  constexpr Rect padding{3, 1, 2, 1};
  constexpr Rect disjoint{-2, 1, 3, 1};
  constexpr Rect crop{2, 1, 1, 1};
  constexpr std::uint64_t revision = 31;
  const Cell blank;
  // Columns 0 through 4 of row 1. The two half-blocks have opposite colors.
  struct Step {
    Rect view;
    std::string_view attempted;
    std::string_view accepted;
    std::string_view warnings;
    std::size_t borrows;
    bool refuse{false};
    bool quiet{false};
  };
  constexpr Step warm{full, "..12Q", "..12Q", "", 1};
  constexpr std::array disjoint_steps{
      warm,
      Step{padding, "...12", "..12Q", "", 2, true},
      Step{padding, "...12", "...12", "S", 3},
      Step{disjoint, "Q....", "...12", "S", 3, true},
      Step{disjoint, "Q....", "Q....", "SS", 3},
      Step{disjoint, "Q....", "Q....", "SS", 3, false, true},
      Step{disjoint, "Q....", "Q....", "SS", 3, false, true}};
  constexpr std::array crop_steps{
      warm, Step{crop, "..Q..", "..Q..", "", 1},
      Step{crop, "..Q..", "..Q..", "P", 1, false, true},
      Step{crop, "..Q..", "..Q..", "P", 1, false, true}};
  const bool disjoint_transition = GENERATE(true, false);
  CAPTURE(disjoint_transition);
  const auto steps = disjoint_transition ? std::span<const Step>{disjoint_steps}
                                         : std::span<const Step>{crop_steps};

  PixelLeaf leaf;
  leaf.art = tfsupport::solid(2, 2, grid_copper);
  leaf.art.pixels()[1] = grid_blue;
  leaf.art.pixels()[2] = grid_blue;
  leaf.placement.fit = PlacementFit::Exact;
  leaf.state.content_revision = revision;

  ScrollPixelApp app;
  REQUIRE(app.outer.set_items(std::array{ScrollViewItem{&leaf, slot}}));
  auto driver = std::make_unique<AnsiRgbDriver>();
  driver->set_cell_pixel_size({1, 2});
  REQUIRE(driver->reported_cell_pixel_size() == Extent{1, 2});
  REQUIRE(driver->preferred_pixel_extent({0, 0, 1, 1}) == Extent{1, 2});
  REQUIRE(driver->supports_image_placement(leaf.placement));
  auto cropped = leaf.placement;
  cropped.source = PixelRect{0, 0, 1, 2};
  REQUIRE_FALSE(driver->supports_image_placement(cropped));

  using Borrow = std::pair<Rect, Extent>;
  using Submission = std::pair<Rect, std::uint64_t>;
  const std::vector<Submission> submitted{{slot, revision}};
  const Screen* logical = nullptr;
  std::vector<Rect> collected;
  std::size_t delivered_at_paint = 0;
  app.paint = [&](Screen& screen, int frame) {
    const auto index = static_cast<std::size_t>(frame);
    REQUIRE(index < steps.size());
    const auto& step = steps[index];
    CAPTURE(frame, step.attempted, step.accepted);
    REQUIRE(app.sink.writes.size() == index);
    // frame_step has already pumped. A warning queued by the previous
    // collection is visible here before this render can add any work.
    check_crop_warnings(app, step.warnings);
    delivered_at_paint = app.errors.size();
    if (frame == 0) {
      CHECK(leaf.submissions.empty());
      CHECK(leaf.state.content_dirty);
    } else {
      CHECK(leaf.submissions == submitted);
      CHECK_FALSE(leaf.state.content_dirty);
    }

    logical = &screen;
    app.sink.refuse = step.refuse;
    app.outer.set_geometry(step.view);
    app.outer.draw(screen);
    const bool visible_padding = step.view == disjoint;
    REQUIRE(app.outer.viewport_rect() ==
            (visible_padding ? Rect{0, 1, 1, 1} : step.view));
    const Rect producer = visible_padding ? Rect{-2, 0, 3, 1} : slot;
    REQUIRE(leaf.rect() == producer);

    // The last iteration is a rendered sentinel. Keep the same authored
    // scene and leave collection out so it cannot enqueue another crop.
    if (index + 1 == steps.size()) return;

    const Screen& cells = screen;
    const int x = app.outer.viewport_rect().x;
    REQUIRE(cells.text_at(x, 1) == "Q");
    const Cell authored = cells.at(x, 1);
    collected.push_back(producer);
    app.collect(app.outer);
    if (visible_padding || step.view == crop) {
      CHECK(cells.text_at(x, 1) == "Q");
      CHECK(cells.at(x, 1) == authored);
    }
    CHECK(leaf.submissions.size() == (frame == 0 ? 0u : 1u));
  };

  const auto check_display = [](const tfsupport::TerminalGrid& grid,
                                std::string_view scene,
                                std::string_view stream) {
    for (std::size_t x = 0; x < scene.size(); ++x) {
      const char mark = scene[x];
      CAPTURE(stream, x, mark);
      const auto& cell = grid.at(static_cast<int>(x), 1);
      if (mark == '1' || mark == '2') {
        CHECK(cell.text == ansi_block);
        CHECK(cell.fg == (mark == '1' ? 0x0c2238 : 0x1d89d3));
        CHECK(cell.bg == (mark == '1' ? 0x1d89d3 : 0x0c2238));
      } else if (mark == 'Q') {
        CHECK(cell.text == "Q");
        CHECK(cell.fg == 0xc8c8c8);
        CHECK(cell.bg == 0);
      } else {
        CHECK(cell.text == " ");
        CHECK(cell.fg == 0xe0e0f0);
        CHECK(cell.bg == 0x0a0a14);
      }
      CHECK(cell.attrs == Attr::None);
    }
  };

  tfsupport::TerminalGrid display(grid_cols, grid_rows);
  std::size_t observations = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const auto index = observations++;
    REQUIRE(index < steps.size());
    REQUIRE(app.frame == static_cast<int>(index + 1));
    const auto& step = steps[index];
    CAPTURE(index, step.attempted, step.accepted);
    REQUIRE(app.sink.writes.size() == index + 1);
    REQUIRE(app.sink.accepted.size() == index + 1);
    REQUIRE(app.sink.accepted.back() == !step.refuse);
    CHECK(observed.output_accepted == !step.refuse);
    const auto& wire = app.sink.writes.back();
    CHECK(wire.empty() == step.quiet);
    CHECK(observed.bytes.cells == wire.size());
    CHECK(observed.bytes.image_transmit == 0);
    CHECK(observed.bytes.image_edit == 0);
    require_ansi_vacated_cell_wire(wire);
    CHECK((wire.find(ansi_block) != std::string::npos) ==
          (step.attempted.find('1') != std::string_view::npos));

    auto attempted = display;
    attempted.feed(wire);
    check_display(attempted, step.attempted, "attempted");
    if (app.sink.accepted.back()) display = std::move(attempted);
    check_display(display, step.accepted, "accepted");

    REQUIRE(logical);
    for (std::size_t x = 0; x < step.attempted.size(); ++x) {
      const auto col = static_cast<int>(x);
      if (step.attempted[x] == 'Q')
        CHECK(logical->text_at(col, 1) == "Q");
      else
        CHECK(logical->at(col, 1) == blank);
    }
    CHECK(app.errors.size() == delivered_at_paint);
    CHECK(leaf.enumerations == static_cast<int>(collected.size()));
    CHECK(leaf.state_rects == collected);
    CHECK(leaf.placement_rects == collected);
    CHECK(leaf.encoded_borrows == std::vector<Rect>(step.borrows, slot));
    CHECK(leaf.borrows == std::vector<Borrow>(step.borrows, {slot, {3, 2}}));
    CHECK(leaf.submissions == submitted);
    CHECK(leaf.state.content_revision == revision);
    CHECK_FALSE(leaf.state.content_dirty);
  });

  app.run(static_cast<int>(steps.size()), std::move(driver));
  CHECK(app.frame == static_cast<int>(steps.size()));
  CHECK(observations == steps.size());
  // ANSI shutdown detaches the sink without adding a cleanup write.
  CHECK(app.sink.writes.size() == steps.size());
  CHECK(app.sink.accepted.size() == steps.size());
}

namespace {

constexpr Rect extent_view{1, 0, 2, 1};
constexpr Rect extent_producer{0, 0, 2, 1};
constexpr int extent_cols = 4;
constexpr int extent_rows = 2;
using ExtentSubmission = std::pair<Rect, std::uint64_t>;

auto extent_frame(ScrollPixelApp& app, const FrameObservation& observed,
                  bool accepted) -> const std::string& {
  REQUIRE(app.sink.writes.size() == static_cast<std::size_t>(app.frame));
  REQUIRE(app.sink.accepted.size() == app.sink.writes.size());
  CHECK(app.sink.accepted.back() == accepted);
  CHECK(observed.output_accepted == accepted);
  const auto& wire = app.sink.writes.back();
  CHECK(observed.bytes.total() == wire.size());
  REQUIRE_FALSE(wire.empty());
  return wire;
}

// Paint on the actual collection grid. The pre-collection controls use
// the same physical destination and producer rectangle as the late cases.
auto collect_extent(ScrollPixelApp& app, Screen& screen, bool blank) -> void {
  app.outer.draw(screen);
  const Rect visible =
      extent_view.intersect({0, 0, screen.cols(), screen.rows()});
  if (visible.empty()) {
    REQUIRE(app.outer.viewport_rect().empty());
  } else {
    REQUIRE(app.outer.viewport_rect() == visible);
    REQUIRE(app.plate.rect() == extent_producer);
  }
  for (int x = visible.x; x < visible.x + visible.w; ++x)
    REQUIRE(screen.text_at(x, 0) == "Q");
  app.collect(app.outer);
  for (int x = visible.x; x < visible.x + visible.w; ++x) {
    if (blank)
      REQUIRE(screen.text_at(x, 0).empty());
    else
      REQUIRE(screen.text_at(x, 0) == "Q");
  }
}

auto extent_apc_id(const tfsupport::Apc& apc, std::string_view key)
    -> std::uint32_t {
  if (!tfsupport::has_key(apc, key)) return 0;
  const auto value = key_value(apc, key);
  std::uint32_t id = 0;
  const auto [end, error] =
      std::from_chars(value.data(), value.data() + value.size(), id);
  CAPTURE(key, value);
  REQUIRE(error == std::errc{});
  REQUIRE(end == value.data() + value.size());
  return id;
}

auto check_extent_shape(const tfsupport::Apc& apc, int columns,
                        PixelRect source) -> void {
  CAPTURE(apc.keys, columns);
  CHECK(key_value(apc, "c") == std::to_string(columns));
  CHECK(key_value(apc, "r") == "1");
  if (!source.empty()) {
    check_crop(apc, source);
  } else {
    for (const auto key : {"x", "y", "w", "h"})
      CHECK_FALSE(tfsupport::has_key(apc, key));
  }
}

// The direct, single-chunk Classic commands used by these fixtures. A
// submitted PNG root is tracked here independently of its scripted OK and
// the driver's residency accounting.
struct ExtentKittyDisplay {
  struct Placement {
    std::uint32_t image;
    std::uint32_t id;
    tfsupport::Apc command;
  };

  std::set<std::uint32_t> images;
  std::vector<Placement> live;

  auto feed(std::string_view wire, std::uint32_t expected_image, int columns,
            PixelRect source, bool changed) -> void {
    std::size_t placement_count = 0;
    for (const auto& apc : tfsupport::apcs(wire)) {
      const auto action = key_value(apc, "a");
      const auto image = extent_apc_id(apc, "i");
      const auto placement = extent_apc_id(apc, "p");
      CAPTURE(apc.keys);
      REQUIRE(image != 0);
      const auto erase = [&](std::uint32_t id) {
        std::erase_if(live, [&](const Placement& entry) {
          return entry.image == image && (id == 0 || entry.id == id);
        });
      };

      if (action == "t") {
        REQUIRE(apc.has_payload);
        REQUIRE(key_value(apc, "m") != "1");
        erase(0);
        images.insert(image);
      } else if (action == "p") {
        ++placement_count;
        REQUIRE(images.contains(image));
        CHECK(image == expected_image);
        check_extent_shape(apc, columns, source);
        REQUIRE_FALSE(tfsupport::has_key(apc, "U"));
        // The row-two marker puts the cursor away from the image origin.
        CHECK(wire.find("\033[1;2H\033_G" + apc.keys + "\033\\") !=
              std::string_view::npos);
        // A nonzero p= replaces that placement of this image. An omitted
        // or zero p= creates an unnumbered placement each time.
        if (placement != 0) erase(placement);
        live.push_back({image, placement, apc});
      } else {
        REQUIRE(action == "d");
        const auto mode = key_value(apc, "d");
        CAPTURE(mode);
        if (mode == "i") {
          // With no placement id this selects all placements of the image.
          erase(placement);
        } else if (mode == "I") {
          // TermForge's image retirement form frees the entire root.
          REQUIRE(placement == 0);
          erase(0);
          images.erase(image);
        } else {
          FAIL("Unexpected Kitty deletion selector in the observed frame");
        }
      }
    }
    if (columns == 0 || changed) {
      CHECK(placement_count == (columns == 0 ? 0u : 1u));
    } else {
      // A repeat may retain silently or refresh. The live-set check still
      // detects a retirement with no surviving replacement.
      CHECK(placement_count <= 1u);
    }
  }

  auto check(std::uint32_t image, int columns, PixelRect source = {}) const
      -> void {
    CAPTURE(image, columns);
    REQUIRE(images == (image == 0 ? std::set<std::uint32_t>{}
                                  : std::set<std::uint32_t>{image}));
    REQUIRE(live.size() == (columns == 0 ? 0u : 1u));
    if (columns == 0) return;
    const auto& placed = live.front();
    CAPTURE(placed.command.keys);
    CHECK(placed.image == image);
    check_extent_shape(placed.command, columns, source);
  }
};

} // namespace

TEST_CASE("Late ScrollView shrink bounds the attempted ANSI raster",
          "[scrollview][pixels][final-grid]") {
  const int final_cols = GENERATE(4, 2, 1);
  const bool refuse = GENERATE(false, true);
  const bool before_collection = GENERATE(false, true);
  CAPTURE(final_cols, refuse, before_collection);
  const bool full = final_cols == extent_cols;

  ScrollPixelApp app;
  app.plate.art = tfsupport::checker(2, 2, grid_blue, grid_copper);
  app.outer.set_geometry(extent_view);
  REQUIRE(app.outer.set_items(
      std::array{ScrollViewItem{&app.plate, extent_producer}}));

  const Screen* logical = nullptr;
  constexpr std::array markers{"A", "B", "C"};
  app.paint = [&](Screen& screen, int frame) {
    const int collection_cols =
        frame == 1 && before_collection ? final_cols : extent_cols;
    if (screen.cols() != collection_cols || screen.rows() != extent_rows)
      screen.resize(collection_cols, extent_rows);
    logical = &screen;
    REQUIRE(screen.cols() == collection_cols);
    if (frame != 0) collect_extent(app, screen, collection_cols == extent_cols);
    screen.write_text(0, 1, markers[frame], Rgb{}, Rgb{});
    app.sink.refuse = frame == 1 && refuse;
    if (frame == 1 && !before_collection && !full)
      screen.resize(final_cols, extent_rows);
  };

  // Keep the observer grid wide enough to see the stale second half-block.
  // Decoding on a two-column grid could discard the very write under test.
  tfsupport::TerminalGrid accepted_grid(extent_cols, extent_rows);
  int observed_frames = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = observed_frames++;
    CAPTURE(frame);
    const bool accepted = frame != 1 || !refuse;
    const auto& wire = extent_frame(app, observed, accepted);
    REQUIRE(logical);
    CHECK(logical->cols() == (frame == 1 ? final_cols : extent_cols));
    CHECK(logical->rows() == extent_rows);

    const bool accepted_full = full && !refuse;
    const bool raster = (frame == 1 && full) || frame == 2;
    const bool fallback = frame == 1 && final_cols == 2;
    std::size_t blocks = 0;
    for (std::size_t pos = wire.find(ansi_block); pos != std::string::npos;
         pos = wire.find(ansi_block, pos + ansi_block.size()))
      ++blocks;
    CHECK(blocks == (raster && !(frame == 2 && accepted_full) ? 2u : 0u));

    auto attempted = accepted_grid;
    attempted.feed(wire);
    CHECK(attempted.at(0, 1).text == markers[frame]);
    const std::string_view first = raster ? ansi_block : fallback ? "Q" : " ";
    CHECK(attempted.at(1, 0).text == first);
    CHECK(attempted.at(2, 0).text == (raster ? ansi_block : " "));
    if (raster) {
      CHECK(attempted.at(1, 0).fg == 0x1d89d3);
      CHECK(attempted.at(1, 0).bg == 0x0c2238);
      CHECK(attempted.at(2, 0).fg == 0x0c2238);
      CHECK(attempted.at(2, 0).bg == 0x1d89d3);
    }
    if (fallback) CHECK(logical->text_at(1, 0) == "Q");
    if (app.sink.accepted.back()) accepted_grid = attempted;
    CHECK(accepted_grid.at(0, 1).text == (accepted ? markers[frame] : "A"));
    if (!accepted) {
      CHECK(accepted_grid.at(1, 0).text == " ");
      CHECK(accepted_grid.at(2, 0).text == " ");
    }
    const bool submitted = frame == 2 || (frame == 1 && accepted_full);
    CHECK(app.plate.state.content_dirty == !submitted);
    CHECK(app.plate.submissions ==
          (submitted ? std::vector<ExtentSubmission>{{extent_producer, 7}}
                     : std::vector<ExtentSubmission>{}));
  });
  auto driver = std::make_unique<AnsiRgbDriver>();
  REQUIRE(driver->supports_image_placement(app.plate.placement));
  auto cropped = app.plate.placement;
  cropped.source = PixelRect{0, 0, 1, 2};
  REQUIRE_FALSE(driver->supports_image_placement(cropped));
  app.run(3, std::move(driver));
  CHECK(observed_frames == 3);
  if (final_cols == 2) {
    CHECK(std::ranges::any_of(app.errors, [](const ErrorEvent& error) {
      return error.severity == Severity::Warning && error.source == "app" &&
             error.message.starts_with("ScrollView pixel region:");
    }));
  }
}

TEST_CASE("Late ScrollView shrink bounds attempted Kitty Classic placements",
          "[scrollview][pixels][final-grid]") {
  const bool refuse = GENERATE(false, true);
  const bool before_collection = GENERATE(false, true);
  int final_cols = extent_cols;
  int source_width = 2;
  SECTION("fully visible") {
  }
  SECTION("integral partial crop") {
    final_cols = 2;
  }
  SECTION("fractional partial crop") {
    final_cols = 2;
    source_width = 3;
  }
  SECTION("disjoint") {
    final_cols = 1;
  }
  CAPTURE(final_cols, source_width, refuse, before_collection);

  ScrollPixelApp app;
  app.plate.art = tfsupport::checker(source_width, 2, grid_blue, grid_copper);
  app.outer.set_geometry(extent_view);
  REQUIRE(app.outer.set_items(
      std::array{ScrollViewItem{&app.plate, extent_producer}}));
  auto driver = std::make_unique<KittyDriver>();
  const auto& kitty = *driver;

  const bool integral = final_cols == 2 && source_width == 2;
  const bool fractional = final_cols == 2 && source_width == 3;
  const int narrow_columns = final_cols == extent_cols ? 2 : integral ? 1 : 0;
  constexpr int first = 1;
  constexpr int grow = 4;
  constexpr std::array markers{"A", "B", "C", "D", "E", "F", "G"};
  const auto frame_refused = [&](int frame) {
    return refuse && (frame == first || (frame == grow && integral));
  };

  const Screen* logical = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    const bool narrow = frame >= first && frame < grow;
    const bool late_shrink = frame == first && !before_collection;
    const int collection_cols =
        narrow && !late_shrink ? final_cols : extent_cols;
    if (screen.cols() != collection_cols || screen.rows() != extent_rows)
      screen.resize(collection_cols, extent_rows);
    logical = &screen;
    REQUIRE(screen.cols() == collection_cols);
    if (frame != 0)
      collect_extent(app, screen, collection_cols == extent_cols || integral);
    screen.write_text(0, 1, markers[frame], Rgb{}, Rgb{});
    app.sink.refuse = frame_refused(frame);
    if (late_shrink && final_cols != extent_cols)
      screen.resize(final_cols, extent_rows);
  };

  const PixelRect narrow_crop = integral ? PixelRect{0, 0, 1, 2} : PixelRect{};
  std::uint32_t accepted_id = 0;
  ExtentKittyDisplay accepted_images;
  tfsupport::TerminalGrid accepted_grid(extent_cols, extent_rows);
  int observed_frames = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = observed_frames++;
    const bool accepted = !frame_refused(frame);
    const auto& wire = extent_frame(app, observed, accepted);
    CAPTURE(frame, wire);
    REQUIRE(logical);
    const bool narrow = frame >= first && frame < grow;
    CHECK(logical->cols() == (narrow ? final_cols : extent_cols));
    CHECK(logical->rows() == extent_rows);

    const bool upload = (narrow_columns != 0 &&
                         (frame == first || (frame == first + 1 && refuse))) ||
                        (frame == grow && narrow_columns == 0);
    CHECK(tfsupport::total_data_transmits(wire) == (upload ? 1 : 0));
    auto attempted_id = accepted_id;
    if (upload) {
      const auto chunks = tfsupport::transmit_chunks(tfsupport::apcs(wire));
      REQUIRE(chunks.size() == 1);
      CHECK(key_value(chunks.front(), "a") == "t");
      attempted_id = extent_apc_id(chunks.front(), "i");
      REQUIRE(attempted_id != 0);
      const auto bytes = std::as_bytes(app.plate.art.pixels());
      CHECK(tfsupport::reassemble(wire) ==
            std::vector<std::byte>(bytes.begin(), bytes.end()));
    }

    int columns = narrow ? narrow_columns : 2;
    if (frame == 0) columns = 0;
    const bool growing = frame == grow || (frame == grow + 1 && refuse);
    const bool placement_changed = upload || (integral && growing);
    const auto crop = narrow ? narrow_crop : PixelRect{};
    auto attempted_images = accepted_images;
    attempted_images.feed(wire, attempted_id, columns, crop, placement_changed);
    attempted_images.check(attempted_id, columns, crop);
    if (app.sink.accepted.back()) {
      accepted_images = std::move(attempted_images);
      accepted_id = attempted_id;
    }
    int live_columns = columns;
    if (!accepted) live_columns = narrow ? 0 : narrow_columns;
    accepted_images.check(accepted_id, live_columns,
                          live_columns == 1 ? narrow_crop : PixelRect{});

    auto attempted = accepted_grid;
    attempted.feed(wire);
    CHECK(attempted.at(0, 1).text == markers[frame]);
    if (narrow && fractional) {
      CHECK(attempted.at(1, 0).text == "Q");
      CHECK(logical->text_at(1, 0) == "Q");
    }
    if (app.sink.accepted.back()) accepted_grid = attempted;
    CHECK(accepted_grid.at(0, 1).text == markers[accepted ? frame : frame - 1]);

    const bool committed = accepted_id != 0;
    const auto payload_bytes = std::as_bytes(app.plate.art.pixels()).size();
    CHECK(kitty.residency() ==
          (committed ? ImageResidency{0, 1, payload_bytes} : ImageResidency{}));
    CHECK(app.plate.state.content_dirty == !committed);
    CHECK(app.plate.submissions ==
          (committed ? std::vector<ExtentSubmission>{{extent_producer, 7}}
                     : std::vector<ExtentSubmission>{}));
  });
  app.run(static_cast<int>(markers.size()), std::move(driver));
  CHECK(observed_frames == static_cast<int>(markers.size()));
  if (fractional) {
    CHECK(std::ranges::any_of(app.errors, [](const ErrorEvent& error) {
      return error.severity == Severity::Warning && error.source == "app" &&
             error.message.starts_with("ScrollView pixel region:");
    }));
  }
}

TEST_CASE(
    "A delayed Kitty OK keeps its producer rectangle through a late shrink",
    "[scrollview][pixels][final-grid]") {
  const bool refuse = GENERATE(false, true);
  const bool before_collection = GENERATE(false, true);
  CAPTURE(refuse, before_collection);
  // The same valid 100 by 70 grayscale PNG used by the opaque transition case.
  constexpr std::array<unsigned char, 78> png{
      0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
      0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x46,
      0x01, 0x00, 0x00, 0x00, 0x00, 0x12, 0xfd, 0x0c, 0xc4, 0x00, 0x00, 0x00,
      0x15, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0x8f, 0x0c, 0x18,
      0x46, 0x79, 0xa3, 0xbc, 0x51, 0xde, 0x10, 0xe7, 0x01, 0x00, 0x67, 0xb1,
      0x8a, 0xa0, 0xd8, 0xaf, 0x23, 0x82, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
      0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
  };
  constexpr Rect uploaded_producer{0, -1, 2, 2};
  constexpr Rect current_producer{0, 0, 2, 2};

  ScrollPixelApp app;
  app.plate.opaque = true;
  app.plate.opaque_art.bytes = std::as_bytes(std::span{png});
  // The third column accommodates the vertical scrollbar.
  app.outer.set_geometry({1, 0, 3, 1});
  REQUIRE(app.outer.set_items(
      std::array{ScrollViewItem{&app.plate, current_producer}}));
  REQUIRE(app.outer.set_offset(1));
  auto driver = std::make_unique<KittyDriver>();
  const auto& kitty = *driver;

  constexpr int reply = 1;
  constexpr int grow = 4;
  constexpr std::array markers{"A", "B", "C", "D", "E", "F", "G"};
  const auto frame_refused = [&](int frame) {
    return refuse && (frame == reply || frame == grow);
  };

  const Screen* logical = nullptr;
  app.paint = [&](Screen& screen, int frame) {
    logical = &screen;
    if (frame == 0 || frame == grow) screen.resize(extent_cols, extent_rows);
    if (frame == reply) {
      REQUIRE(app.outer.set_offset(0));
      if (before_collection) screen.resize(2, extent_rows);
    }
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() ==
            Rect{1, 0, screen.cols() == 2 ? 1 : 2, 1});
    const Rect producer = frame == 0 ? uploaded_producer : current_producer;
    REQUIRE(app.plate.rect() == producer);
    if (frame == reply) {
      REQUIRE(app.plate.submissions.empty());
      if (!before_collection) {
        REQUIRE(screen.write_text(1, 0, "界", ansi_fg, ansi_bg, ansi_style) ==
                2);
      }
    }
    app.collect(app.outer);
    if (frame == reply) {
      REQUIRE(screen.text_at(1, 0).empty());
      CHECK(app.plate.submissions ==
            std::vector<ExtentSubmission>{{uploaded_producer, 7}});
      if (!before_collection) {
        REQUIRE(screen.text_at(2, 0).empty());
        screen.resize(2, extent_rows);
      }
    }
    screen.write_text(0, 1, markers[frame], Rgb{}, Rgb{});
    app.sink.refuse = frame_refused(frame);
  };

  std::uint32_t uploaded_id = 0;
  ExtentKittyDisplay accepted_images;
  tfsupport::TerminalGrid accepted_grid(extent_cols, extent_rows);
  int observed_frames = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = observed_frames++;
    const bool accepted = !frame_refused(frame);
    const auto& wire = extent_frame(app, observed, accepted);
    CAPTURE(frame, wire);
    REQUIRE(logical);
    const bool narrow = frame >= reply && frame < grow;
    CHECK(logical->cols() == (narrow ? 2 : extent_cols));
    CHECK(logical->rows() == extent_rows);
    if (frame == 0) {
      const auto chunks = tfsupport::transmit_chunks(tfsupport::apcs(wire));
      REQUIRE(chunks.size() == 1);
      CHECK(key_value(chunks.front(), "a") == "t");
      CHECK(key_value(chunks.front(), "f") == "100");
      CHECK(key_value(chunks.front(), "q") == "0");
      const auto bytes = std::as_bytes(std::span{png});
      CHECK(tfsupport::reassemble(wire) ==
            std::vector<std::byte>(bytes.begin(), bytes.end()));
      uploaded_id = extent_apc_id(chunks.front(), "i");
      REQUIRE(uploaded_id != 0);
      CHECK(app.plate.submissions.empty());
      CHECK(app.plate.state.content_dirty);
      app.incoming = "\033_Gi=" + std::to_string(uploaded_id) + ";OK\033\\";
    } else {
      CHECK(tfsupport::total_data_transmits(wire) == 0);
      CHECK(app.plate.submissions ==
            std::vector<ExtentSubmission>{{uploaded_producer, 7}});
      CHECK_FALSE(app.plate.state.content_dirty);
    }

    constexpr PixelRect narrow_crop{0, 0, 50, 35};
    constexpr PixelRect grown_crop{0, 0, 100, 35};
    int columns = narrow ? 1 : 2;
    if (frame == 0) columns = 0;
    const bool retry = refuse && (frame == reply + 1 || frame == grow + 1);
    const bool placement_changed = frame == reply || frame == grow || retry;
    const auto crop = narrow ? narrow_crop : grown_crop;
    auto attempted_images = accepted_images;
    attempted_images.feed(wire, uploaded_id, columns, crop, placement_changed);
    attempted_images.check(uploaded_id, columns, crop);
    if (app.sink.accepted.back()) accepted_images = std::move(attempted_images);
    int live_columns = columns;
    if (!accepted) live_columns = narrow ? 0 : 1;
    accepted_images.check(uploaded_id, live_columns,
                          live_columns == 1 ? narrow_crop : grown_crop);
    CHECK(kitty.residency() == ImageResidency{0, 1, png.size()});

    auto attempted = accepted_grid;
    attempted.feed(wire);
    CHECK(attempted.at(0, 1).text == markers[frame]);
    if (app.sink.accepted.back()) accepted_grid = attempted;
    CHECK(accepted_grid.at(0, 1).text == markers[accepted ? frame : frame - 1]);
  });
  app.run(static_cast<int>(markers.size()), std::move(driver));
  CHECK(observed_frames == static_cast<int>(markers.size()));
  CHECK(app.plate.encoded_borrows == std::vector<Rect>{uploaded_producer});
  CHECK(app.plate.borrows.empty());
}

TEST_CASE("ScrollView settles generation zero once through a refused crop",
          "[scrollview][pixels][delayed-credit]") {
  bool supersede = false;
  SECTION("Zero is current through the reply") {
  }
  SECTION("Generation one supersedes zero before the reply") {
    supersede = true;
  }

  ScrollPixelApp app;
  auto& plate = app.plate;
  plate.opaque = true;
  plate.state.content_revision = 0;
  REQUIRE(
      app.outer.set_items(std::array{ScrollViewItem{&plate, extent_producer}}));

  using Submission = std::pair<Rect, std::uint64_t>;
  const auto check_credit = [&](int frame) {
    const bool credited = supersede ? frame == 5 : frame >= 1;
    const auto revision = supersede ? 1u : 0u;
    CHECK(plate.state.content_dirty == !credited);
    CHECK(plate.submissions ==
          (credited ? std::vector<Submission>{{extent_producer, revision}}
                    : std::vector<Submission>{}));
  };
  const auto output_refused = [](int frame) {
    return frame == 1 || frame == 3;
  };
  app.paint = [&](Screen& screen, int frame) {
    REQUIRE(app.incoming.empty());
    if (screen.cols() != extent_cols || screen.rows() != extent_rows)
      screen.resize(extent_cols, extent_rows);
    const bool cropped = frame == 1 || frame == 2;
    app.outer.set_geometry(cropped ? Rect{1, 0, 1, 1} : extent_view);
    app.outer.draw(screen);
    REQUIRE(app.outer.viewport_rect() ==
            (cropped ? Rect{1, 0, 1, 1} : extent_view));
    REQUIRE(plate.rect() == extent_producer);
    app.collect(app.outer);
    if (cropped) CHECK(screen.text_at(1, 0) == "Q");
    check_credit(frame); // Observe state before the current sink write.
    screen.write_text(0, 1, std::to_string(frame), Rgb{}, Rgb{});
    app.sink.refuse = output_refused(frame);
  };

  auto driver = std::make_unique<KittyDriver>();
  driver->set_placement_mode(KittyDriver::PlacementMode::UnicodePlaceholders);
  REQUIRE(driver->supports_image_placement({}));
  ImagePlacementOptions crop;
  crop.source = PixelRect{0, 0, 50, 70};
  REQUIRE_FALSE(driver->supports_image_placement(crop));

  std::uint32_t id = 0;
  const auto reply_ok = [&] {
    app.incoming = "\033_Gi=" + std::to_string(id) + ";OK\033\\";
  };
  int observed_frames = 0;
  app.set_frame_observer([&](const FrameObservation& observed) {
    const int frame = observed_frames++;
    const auto& wire = extent_frame(app, observed, !output_refused(frame));
    CAPTURE(frame, wire);
    const auto payload = [&] {
      return std::vector<std::byte>(plate.opaque_bytes.begin(),
                                    plate.opaque_bytes.end());
    };
    if (frame == 0) {
      const auto chunks = tfsupport::transmit_chunks(tfsupport::apcs(wire));
      REQUIRE(chunks.size() == 1);
      CHECK(key_value(chunks.front(), "a") == "t");
      CHECK(key_value(chunks.front(), "q") == "0");
      CHECK(tfsupport::reassemble(wire) == payload());
      CHECK(tfsupport::placements(wire).empty());
      id = extent_apc_id(chunks.front(), "i");
      REQUIRE(id != 0);
      if (supersede) {
        plate.opaque_bytes.front() = std::byte{4};
        ++plate.state.content_revision;
      }
      reply_ok();
    } else if (frame == 3 || frame == 4) {
      REQUIRE(supersede);
      CHECK(tfsupport::total_data_transmits(wire) == 1);
      CHECK(tfsupport::frame_updates_of(wire, id) == 1);
      CHECK(tfsupport::reassemble(wire) == payload());
      if (frame == 4) reply_ok();
    } else {
      CHECK(tfsupport::total_data_transmits(wire) == 0);
      if (frame <= 2) CHECK(tfsupport::placements(wire).empty());
      if (frame == 1) reply_ok(); // Duplicate with no matching operation.
    }
    CHECK(tfsupport::data_deletes_of(wire, id) == 0);
    CHECK(plate.encoded_borrows.size() == (frame < 3    ? 1u
                                           : frame == 3 ? 2u
                                                        : 3u));
    CHECK(plate.borrows.empty());
    check_credit(frame);
  });
  const int frames = supersede ? 6 : 3;
  app.run(frames, std::move(driver));
  CHECK(observed_frames == frames);
  CHECK(app.incoming.empty());
}
