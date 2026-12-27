// App recovery must reuse committed roots, not projected refused handles.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "support/apc.hpp"
#include "support/terminal_grid.hpp"
#include "termforge/core/app.hpp"
#include "termforge/core/byte_sink.hpp"
#include "termforge/core/screen.hpp"
#include "termforge/drivers/ansi_rgb_driver.hpp"
#include "termforge/drivers/kitty_driver.hpp"
#include "termforge/widgets/widget.hpp"

using namespace termforge;
namespace {
enum class Payload { Raw, Rgba, Rgb, Png };
enum class Change { Content, Move, Extent, Format, Kind, Cells, None };

class Producer final : public Widget {
 public:
  Payload kind{Payload::Raw};
  Image image{2, 2, std::vector<Pixel>(4, Pixel{80, 90, 100, 255})};
  std::vector<std::byte> bytes;
  EncodedImage encoded{};
  bool dirty{true};
  std::uint64_t revision{1};
  int raw_calls{0}, encoded_calls{0}, submissions{0};

  auto update(Payload next, Extent extent = {2, 2}) -> void {
    kind = next;
    image = Image{extent.w, extent.h,
                  std::vector<Pixel>(static_cast<std::size_t>(extent.w) *
                                         static_cast<std::size_t>(extent.h),
                                     Pixel{140, 150, 160, 255})};
    const auto format = kind == Payload::Rgb   ? ImageFormat::Rgb24
                        : kind == Payload::Png ? ImageFormat::Png
                                               : ImageFormat::Rgba32;
    const auto size =
        kind == Payload::Png
            ? 7U
            : image.pixels().size() * (kind == Payload::Rgb ? 3U : 4U);
    bytes.assign(size, static_cast<std::byte>(revision));
    encoded = {format, bytes, extent};
    dirty = true;
    ++revision;
  }
  auto draw(Screen& screen) -> void override {
    const auto r = rect();
    screen.fill_rect(r.x, r.y, r.w, r.h, {}, {});
    if (!r.empty()) screen.write_text(r.x, r.y, "Q", {}, {});
  }
  auto pixel_regions() -> std::vector<Rect> override { return {rect()}; }
  auto draw_encoded_pixels(Rect) -> const EncodedImage* override {
    ++encoded_calls;
    return kind == Payload::Raw ? nullptr : &encoded;
  }
  auto draw_pixels(Rect, Extent) -> const Image* override {
    ++raw_calls;
    return &image;
  }
  auto pixel_region_state(Rect) const noexcept -> PixelRegionState override {
    return {PixelRegionMode::Persistent, dirty, revision};
  }
  auto pixel_region_submitted(Rect, std::uint64_t accepted_revision) noexcept
      -> void override {
    ++submissions;
    if (accepted_revision == revision) dirty = false;
  }

  auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
      -> void override {
    pixel_region_submitted(region, revision);
  }
};

struct RecoverySink final : ByteSink {
  std::vector<int> refused{1};
  std::vector<std::string> frames;
  std::vector<bool> accepted;
  auto write(std::span<const char> data)
      -> std::expected<void, ErrorEvent> override {
    const bool ok =
        !std::ranges::contains(refused, static_cast<int>(frames.size()));
    frames.emplace_back(data.begin(), data.end());
    accepted.push_back(ok);
    if (!ok)
      return std::unexpected{
          ErrorEvent{Severity::Warning, "recovery-sink", "refused"}};
    return {};
  }
};

class RecoveryApp final : public App {
 public:
  std::optional<Producer> changed{std::in_place};
  Producer clean;
  RecoverySink sink;
  Change change{Change::Content};
  int mutate_at{1};
  int omit_at{-1};
  bool repeated_collection{false};
  std::vector<std::pair<int, std::string>> replies;
  std::vector<ImageResidency> residency;
  std::vector<FrameBytes> meters;
  std::vector<int> acknowledgements;
  std::vector<bool> dirty;
  std::vector<ErrorEvent> errors;
  int frame{0};

  auto run(KittyDriver::PlacementMode mode, int frames = 4) -> void {
    auto selected = std::make_unique<KittyDriver>();
    selected->set_placement_mode(mode);
    run_with(std::move(selected), frames);
  }
  auto run_with(std::unique_ptr<TerminalDriver> selected, int frames = 4)
      -> void {
    test_run_frames(frames, 20, 8, nullptr, std::move(selected));
  }

 protected:
  auto on_render(Screen& screen) -> void override {
    driver().set_output(&sink);
    residency.push_back(driver().residency());
    meters.push_back(driver().last_frame_bytes());
    acknowledgements.push_back(changed ? changed->submissions : 0);
    dirty.push_back(changed && changed->dirty);
    screen.clear();
    if (frame == omit_at) changed.reset();
    if (changed) {
      if (frame == mutate_at) {
        if (change == Change::Content) changed->update(changed->kind);
        if (change == Change::Extent) changed->update(changed->kind, {3, 2});
        if (change == Change::Format) changed->update(Payload::Rgb);
        if (change == Change::Kind) changed->update(Payload::Rgba);
      }
      const int x = change == Change::Move && frame >= mutate_at ? 4 : 1;
      changed->set_geometry({x, 1, 4, 2});
      changed->draw(screen);
      render_pixel_regions(*changed);
      if (repeated_collection) render_pixel_regions(*changed);
    }
    clean.set_geometry({10, 1, 4, 2});
    clean.draw(screen);
    render_pixel_regions(clean);
    if (change == Change::Cells && frame >= mutate_at)
      screen.write_text(0, 6, "new cell", {}, {});
    ++frame;
  }
  auto on_event(const Event& event) -> void override {
    if (const auto* error = std::get_if<ErrorEvent>(&event))
      errors.push_back(*error);
  }
  auto now_steady() const -> std::chrono::steady_clock::time_point override {
    return m_now;
  }
  auto wait_readable(int ms) -> bool override {
    m_now += std::chrono::milliseconds(ms);
    return std::ranges::any_of(
        replies, [&](const auto& reply) { return reply.first == frame; });
  }
  auto read_available(char* out, int max) -> int override {
    const auto reply =
        std::ranges::find_if(replies, [&](const auto& candidate) {
          return candidate.first == frame;
        });
    if (reply == replies.end() || max < static_cast<int>(reply->second.size()))
      return 0;
    std::copy(reply->second.begin(), reply->second.end(), out);
    const int count = static_cast<int>(reply->second.size());
    replies.erase(reply);
    return count;
  }

 private:
  std::chrono::steady_clock::time_point m_now{};
};

constexpr auto modes =
    std::array{KittyDriver::PlacementMode::Classic,
               KittyDriver::PlacementMode::UnicodePlaceholders};
auto require_sink_error(const RecoveryApp& app, int count = 1) -> void {
  REQUIRE(app.errors.size() == static_cast<std::size_t>(count));
  for (const auto& error : app.errors) {
    CHECK(error.source == "recovery-sink");
    CHECK(error.severity == Severity::Warning);
  }
  for (std::size_t i = 1; i < app.meters.size(); ++i)
    CHECK(app.meters[i].total() == app.sink.frames[i - 1].size());
}
constexpr std::string_view placeholder{"\xF4\x8E\xBB\xAE"};
} // namespace

TEST_CASE("mixed refused content edits preserve unrelated resident roots",
          "[pixelsurface][app][refusal][issue398]") {
  for (const auto mode : modes) {
    CAPTURE(mode);
    RecoveryApp app;
    const auto source = app.clean.image;
    app.run(mode);
    require_sink_error(app);
    REQUIRE(app.changed);
    REQUIRE(app.sink.frames.size() >= 4);
    CHECK_FALSE(app.sink.accepted[1]);
    CHECK(app.dirty[2]);
    CHECK(app.acknowledgements[2] == 1);
    CHECK(app.changed->submissions == 2);
    CHECK(app.changed->raw_calls == 3);
    CHECK_FALSE(app.changed->dirty);
    CHECK(app.clean.submissions == 1);
    CHECK(app.clean.raw_calls == 1);
    CHECK(std::ranges::equal(source.pixels(), app.clean.image.pixels()));
    CHECK(app.residency[2] == ImageResidency{0, 2, 32});
    CHECK(app.residency[3] == ImageResidency{0, 2, 32});
    CHECK(tfsupport::total_transmits(app.sink.frames[2]) == 0);
    CHECK(tfsupport::frame_updates_of(app.sink.frames[2], 272) == 1);
    CHECK(tfsupport::frame_updates_of(app.sink.frames[2], 271) == 0);
    CHECK(tfsupport::data_deletes_of(app.sink.frames[2], 272) == 0);
    CHECK(tfsupport::data_deletes_of(app.sink.frames[2], 271) == 0);
    // A full root replacement retains its historical transmit bucket; only
    // partial edits are image_edit. Retry is exactly the same root payload.
    CHECK(app.meters[3].image_transmit > 0);
    CHECK(app.meters[3].image_transmit == app.meters[2].image_transmit);
    CHECK(app.sink.frames[3].empty());
    if (mode == KittyDriver::PlacementMode::UnicodePlaceholders)
      CHECK(tfsupport::count_of(app.sink.frames[2], placeholder) == 16);
  }
}

TEST_CASE("cell-only refusal repairs placeholder cells without content upload",
          "[pixelsurface][app][refusal][issue398]") {
  for (const auto mode : modes) {
    RecoveryApp app;
    app.change = Change::Cells;
    app.run(mode);
    require_sink_error(app);
    REQUIRE(app.changed);
    CHECK(app.changed->submissions == 1);
    CHECK(app.changed->raw_calls == 1);
    CHECK(app.clean.submissions == 1);
    CHECK(app.clean.raw_calls == 1);
    CHECK(tfsupport::total_data_transmits(app.sink.frames[2]) == 0);
    CHECK(app.sink.frames[3].empty());
    if (mode == KittyDriver::PlacementMode::UnicodePlaceholders)
      CHECK(tfsupport::count_of(app.sink.frames[2], placeholder) == 16);
  }
}

TEST_CASE("ANSI refusal repairs clean raster placements without content ack",
          "[pixelsurface][app][refusal][ansi][issue398]") {
  for (const auto change : {Change::Cells, Change::Content}) {
    RecoveryApp app;
    app.change = change;
    const auto source = app.clean.image;
    app.run_with(std::make_unique<AnsiRgbDriver>());
    require_sink_error(app);
    REQUIRE(app.changed);
    CHECK(tfsupport::count_of(app.sink.frames[2], "\xE2\x96\x80") == 16);
    CHECK(app.clean.raw_calls == 2); // initial raster + cell-shadow repair
    CHECK(app.clean.submissions == 1);
    CHECK_FALSE(app.clean.dirty);
    CHECK(std::ranges::equal(source.pixels(), app.clean.image.pixels()));
    CHECK(app.changed->submissions == (change == Change::Content ? 2 : 1));
    CHECK_FALSE(app.changed->dirty);
    CHECK(app.sink.frames[3].empty());
  }
}

TEST_CASE("refused movement retries placement without recreating its root",
          "[pixelsurface][app][refusal][issue398]") {
  for (const auto mode : modes) {
    RecoveryApp app;
    app.change = Change::Move;
    app.run(mode);
    require_sink_error(app);
    REQUIRE(app.changed);
    CHECK(app.changed->submissions == 1);
    CHECK(app.changed->raw_calls == 1);
    CHECK(app.clean.submissions == 1);
    CHECK(tfsupport::total_data_transmits(app.sink.frames[2]) == 0);
    CHECK(tfsupport::placements_of(app.sink.frames[2], 272) == 1);
    CHECK(tfsupport::data_deletes_of(app.sink.frames[2], 272) == 0);
    CHECK(app.residency[3] == ImageResidency{0, 2, 32});
    CHECK(app.sink.frames[3].empty());
  }
}

TEST_CASE("refused identity changes retain ownership of the old root",
          "[pixelsurface][app][refusal][identity][issue398]") {
  for (const auto mode : modes)
    for (const auto change : {Change::Extent, Change::Format, Change::Kind}) {
      CAPTURE(mode, change);
      RecoveryApp app;
      app.change = change;
      if (change == Change::Format) app.changed->update(Payload::Rgba);
      app.run(mode);
      require_sink_error(app);
      REQUIRE(app.changed);
      CHECK(app.dirty[2]);
      CHECK(app.residency[2] == ImageResidency{0, 2, 32});
      CHECK(app.residency[3].pinned_images == 2);
      const std::uint64_t changed_bytes = change == Change::Extent   ? 24U
                                          : change == Change::Format ? 12U
                                                                     : 16U;
      CHECK(app.residency[3].source_payload_bytes == changed_bytes + 16U);
      CHECK(tfsupport::total_transmits(app.sink.frames[2]) == 1);
      CHECK(tfsupport::data_deletes_of(app.sink.frames[2], 272) == 1);
      CHECK(tfsupport::data_deletes_of(app.sink.frames[2], 271) == 0);
      CHECK(app.clean.submissions == 1);
      CHECK(app.clean.raw_calls == 1);
      CHECK(app.changed->submissions == 2);
      CHECK_FALSE(app.changed->dirty);
      CHECK(app.sink.frames[3].empty());
    }
}

TEST_CASE("omission after refused identity replacement retires restored root",
          "[pixelsurface][app][refusal][retirement][issue398]") {
  for (const auto mode : modes) {
    RecoveryApp app;
    app.change = Change::Extent;
    app.omit_at = 2; // destroy producer; cleanup must hold no Widget pointer
    app.run(mode);
    require_sink_error(app);
    CHECK_FALSE(app.changed);
    CHECK(app.residency[2].pinned_images == 2);
    CHECK(app.residency[3] == ImageResidency{0, 1, 16});
    CHECK(tfsupport::total_data_transmits(app.sink.frames[2]) == 0);
    CHECK(tfsupport::data_deletes_of(app.sink.frames[2], 272) == 1);
    CHECK(tfsupport::data_deletes_of(app.sink.frames[2], 271) == 0);
    CHECK(app.clean.submissions == 1);
    CHECK(app.clean.raw_calls == 1);
    CHECK(app.sink.frames[3].empty());
  }
}

TEST_CASE("initial refused uploads retry only from widget-owned payload",
          "[pixelsurface][app][refusal][initial][issue398]") {
  for (const auto mode : modes)
    for (bool opaque : {false, true}) {
      RecoveryApp app;
      app.change = Change::None;
      app.sink.refused = {0};
      if (opaque) {
        app.changed->update(Payload::Png);
        app.replies.emplace_back(2, "\033_Gi=272;OK\033\\");
      }
      app.run(mode, 5);
      require_sink_error(app);
      REQUIRE(app.changed);
      CHECK(app.residency[1] == ImageResidency{});
      CHECK(app.dirty[1]);
      CHECK(app.acknowledgements[1] == 0);
      CHECK(app.changed->submissions == 1);
      CHECK(app.clean.submissions == 1);
      CHECK(tfsupport::total_transmits(app.sink.frames[1]) == 2);
      CHECK(app.residency[4].pinned_images == 2);
      CHECK(app.sink.frames[4].empty());
    }
}

TEST_CASE("refused opaque replacement awaits the retry's accepted reply",
          "[pixelsurface][app][refusal][opaque][issue398]") {
  for (const auto mode : modes) {
    RecoveryApp app;
    app.changed->update(Payload::Png);
    app.mutate_at = 2;
    app.sink.refused = {2};
    app.replies.emplace_back(1, "\033_Gi=272;OK\033\\");
    app.replies.emplace_back(4, "\033_Gi=272;OK\033\\");
    app.run(mode, 6);
    require_sink_error(app);
    REQUIRE(app.changed);
    CHECK(app.acknowledgements[3] == 1);
    CHECK(app.dirty[3]);
    CHECK(app.changed->submissions == 2);
    CHECK_FALSE(app.changed->dirty);
    CHECK(app.clean.submissions == 1);
    CHECK(app.clean.raw_calls == 1);
    CHECK(tfsupport::total_transmits(app.sink.frames[3]) == 0);
    CHECK(tfsupport::frame_updates_of(app.sink.frames[3], 272) == 1);
    CHECK(app.residency[5] == ImageResidency{0, 2, 23});
    CHECK(app.sink.frames[5].empty());
  }
}

TEST_CASE("repeated refused edits preserve committed roots and dirty work",
          "[pixelsurface][app][refusal][issue398]") {
  for (const auto mode : modes) {
    RecoveryApp app;
    app.sink.refused = {1, 2};
    app.run(mode, 5);
    require_sink_error(app, 2);
    REQUIRE(app.changed);
    CHECK(app.dirty[2]);
    CHECK(app.dirty[3]);
    CHECK(app.acknowledgements[3] == 1);
    CHECK(app.changed->submissions == 2);
    CHECK(app.clean.submissions == 1);
    CHECK(app.clean.raw_calls == 1);
    for (std::size_t i : {2U, 3U}) {
      CHECK(tfsupport::total_transmits(app.sink.frames[i]) == 0);
      CHECK(tfsupport::frame_updates_of(app.sink.frames[i], 272) == 1);
      CHECK(app.residency[i] == ImageResidency{0, 2, 32});
    }
    CHECK(app.residency[4] == ImageResidency{0, 2, 32});
    CHECK(app.sink.frames[4].empty());
  }
}

TEST_CASE("an older opaque OK cannot acknowledge newer refused source content",
          "[pixelsurface][app][refusal][opaque][revision][issue398]") {
  for (const auto mode : modes) {
    RecoveryApp app;
    app.changed->update(Payload::Png);
    app.replies.emplace_back(1, "\033_Gi=272;OK\033\\");
    app.replies.emplace_back(3, "\033_Gi=272;OK\033\\");
    app.run(mode, 5);
    require_sink_error(app);
    REQUIRE(app.changed);
    // Mutation precedes App's initial-reply reconciliation in collect. The
    // old revision must not acknowledge the newer dirty source.
    CHECK(app.acknowledgements[2] == 0);
    CHECK(app.dirty[2]);
    CHECK(app.changed->submissions == 1);
    CHECK_FALSE(app.changed->dirty);
    CHECK(app.clean.submissions == 1);
    CHECK(tfsupport::total_transmits(app.sink.frames[2]) == 0);
    CHECK(tfsupport::frame_updates_of(app.sink.frames[2], 272) == 1);
    CHECK(app.residency[4] == ImageResidency{0, 2, 23});
    CHECK(app.sink.frames[4].empty());
  }
}

TEST_CASE("repeated collection keeps the frame's original handle checkpoint",
          "[pixelsurface][app][refusal][identity][issue398]") {
  for (const auto mode : modes) {
    RecoveryApp app;
    app.change = Change::Extent;
    app.repeated_collection = true;
    app.run(mode);
    require_sink_error(app);
    REQUIRE(app.changed);
    CHECK(app.changed->submissions == 2);
    CHECK(app.clean.submissions == 1);
    CHECK(app.residency[3] == ImageResidency{0, 2, 40});
    CHECK(tfsupport::data_deletes_of(app.sink.frames[2], 272) == 1);
    CHECK(tfsupport::total_transmits(app.sink.frames[2]) == 1);
    CHECK(app.sink.frames[3].empty());
  }
}

namespace {
// An older resident driver: hashes advance before the sink write and inherited
// retain_pinned delegates to draw_pinned. It deliberately does not know #398.
class LegacyResidentDriver final : public TerminalDriver {
 public:
  int pins{0}, replacements{0}, retirements{0};
  auto init() -> std::expected<void, ErrorEvent> override { return {}; }
  auto draw_text(int, int, std::string_view, Rgb, Rgb, Attr) -> void override {}
  auto draw_image(Rect, const Image&)
      -> std::expected<void, ErrorEvent> override {
    return std::unexpected{
        ErrorEvent{Severity::Warning, "legacy", "no immediate images"}};
  }
  auto preferred_pixel_extent(Rect cells) const noexcept -> Extent override {
    return {cells.w, cells.h};
  }
  auto capabilities() const noexcept -> Capabilities override {
    return {.kitty_graphics = true, .truecolor = true};
  }
  auto max_pinned_images() const noexcept -> std::size_t override { return 8; }
  auto pin_image(const Image& image)
      -> std::expected<PinnedImage, ErrorEvent> override {
    const auto id = ++m_id;
    m_roots.emplace(id, image.at(0, 0));
    ++pins;
    m_buffer += 'T';
    tally_image_transmit(1);
    return PinnedImage{id, instance_token(), id};
  }
  auto replace_pinned(PinnedImage pin, const Image& image)
      -> std::expected<void, ErrorEvent> override {
    auto& pixel = m_roots.at(pin.id);
    if (pixel == image.at(0, 0)) return {};
    pixel = image.at(0, 0); // deliberately not rolled back after refusal
    ++replacements;
    append_edit('F');
    return {};
  }
  auto unpin_image(PinnedImage pin)
      -> std::expected<void, ErrorEvent> override {
    m_roots.erase(pin.id);
    ++retirements;
    append_edit('D');
    return {};
  }
  auto draw_pinned(Rect, PinnedImage, PlacementFit)
      -> std::expected<void, ErrorEvent> override {
    append_edit('P');
    return {};
  }
  auto flush() -> void override {
    (void)emit_frame(m_buffer);
    m_buffer.clear();
  }

 private:
  auto append_edit(char command) -> void {
    m_buffer += command;
    tally_image_edit(1);
  }
  std::uint32_t m_id{0};
  std::unordered_map<std::uint32_t, Pixel> m_roots;
  std::string m_buffer;
};
} // namespace

TEST_CASE("legacy resident drivers retain conservative refused-write recovery",
          "[pixelsurface][app][refusal][legacy][issue398]") {
  RecoveryApp app;
  auto selected = std::make_unique<LegacyResidentDriver>();
  auto* legacy = selected.get();
  CHECK_FALSE(legacy->supports_pinned_image_rollback());
  app.run_with(std::move(selected));
  require_sink_error(app);
  REQUIRE(app.changed);
  CHECK(legacy->pins == 4);
  CHECK(legacy->replacements == 1);
  CHECK(legacy->retirements == 2);
  CHECK(app.changed->submissions == 2);
  CHECK(app.clean.submissions == 2);
  CHECK(app.clean.raw_calls == 2);
  CHECK_FALSE(app.changed->dirty);
  CHECK_FALSE(app.clean.dirty);
}

namespace {

constexpr std::size_t ordinary_frames = 6;
constexpr std::size_t ordinary_refusal = 3;
constexpr int ordinary_cols = 8;
constexpr int ordinary_rows = 3;

using HalfColors = std::array<Pixel, 2>;
constexpr HalfColors a_initial{Pixel{180, 20, 30, 255},
                               Pixel{100, 30, 40, 255}};
constexpr HalfColors a_update{Pixel{40, 170, 50, 255},
                              Pixel{50, 100, 60, 255}};
constexpr HalfColors a_retry{Pixel{190, 130, 60, 255},
                             Pixel{110, 80, 40, 255}};
constexpr HalfColors b_initial{Pixel{50, 60, 190, 255},
                               Pixel{60, 70, 110, 255}};

struct OrdinaryCalls {
  int regions{};
  int children{};
  int state{};
  int placement{};
  int encoded{};
  int raw{};
  int declined{};
  int acknowledgements{};
  Rect borrow_rect{};
  Extent preferred{};
  std::uint64_t borrowed_revision{};
  Rect ack_rect{};
  std::uint64_t ack_revision{};
};

class OrdinaryRaster final : public Widget {
 public:
  OrdinaryRaster(Rect region, std::string_view baseline,
                 const HalfColors& colors)
      : m_baseline{baseline}, m_image{1, 2, {colors[0], colors[1]}} {
    set_geometry(region);
  }

  auto begin_frame(std::size_t frame, bool decline = false) -> void {
    m_frame = frame;
    m_decline = decline;
  }

  auto update(const HalfColors& colors) -> void {
    m_image = Image{1, 2, {colors[0], colors[1]}};
    m_content_dirty = true;
    ++m_revision;
  }

  [[nodiscard]] auto calls(std::size_t frame) const -> const OrdinaryCalls& {
    return m_calls.at(frame);
  }

  [[nodiscard]] auto content_dirty() const -> bool { return m_content_dirty; }

  auto draw(Screen& screen) -> void override {
    screen.write_text(rect().x, rect().y, m_baseline, Rgb{240, 240, 240},
                      Rgb{});
  }

  auto pixel_regions() -> std::vector<Rect> override {
    ++m_calls[m_frame].regions;
    return {rect()};
  }

  auto pixel_children() -> std::vector<Widget*> override {
    ++m_calls[m_frame].children;
    return {};
  }

  auto pixel_region_state(Rect) const noexcept -> PixelRegionState override {
    ++m_calls[m_frame].state;
    return {PixelRegionMode::Persistent, m_content_dirty, m_revision};
  }

  auto pixel_placement(Rect) const noexcept -> ImagePlacementOptions override {
    ++m_calls[m_frame].placement;
    return {};
  }

  auto draw_encoded_pixels(Rect) -> const EncodedImage* override {
    ++m_calls[m_frame].encoded;
    return nullptr;
  }

  auto draw_pixels(Rect region, Extent preferred) -> const Image* override {
    auto& calls = m_calls[m_frame];
    ++calls.raw;
    calls.borrow_rect = region;
    calls.preferred = preferred;
    calls.borrowed_revision = m_revision;
    if (!m_decline) return &m_image;
    ++calls.declined;
    return nullptr;
  }

  auto pixel_region_submitted(Rect region, std::uint64_t revision) noexcept
      -> void override {
    auto& calls = m_calls[m_frame];
    ++calls.acknowledgements;
    calls.ack_rect = region;
    calls.ack_revision = revision;
    if (region == rect() && revision == m_revision) m_content_dirty = false;
  }

  auto pixel_region_acknowledged(Rect region, std::uint64_t revision) noexcept
      -> void override {
    pixel_region_submitted(region, revision);
  }

 private:
  std::string_view m_baseline;
  Image m_image;
  mutable std::array<OrdinaryCalls, ordinary_frames> m_calls{};
  std::size_t m_frame{};
  std::uint64_t m_revision{1};
  bool m_content_dirty{true};
  bool m_decline{};
};

class OrdinaryOverlapApp final : public App {
 public:
  OrdinaryOverlapApp(bool overlap, bool reverse_order, bool decline_clean)
      : b{{overlap ? 2 : 4, 1, 1, 1}, "B", b_initial},
        m_reverse_order{reverse_order}, m_decline_clean{decline_clean} {
    sink.refused = {static_cast<int>(ordinary_refusal)};
  }

  OrdinaryRaster a{{2, 1, 1, 1}, "A", a_initial};
  OrdinaryRaster b;
  RecoverySink sink;
  std::vector<ErrorEvent> errors;
  std::vector<FrameObservation> observations;
  std::vector<std::array<bool, 2>> dirty_after;

  auto run() -> void {
    set_frame_observer([this](const FrameObservation& observation) {
      observations.push_back(observation);
      dirty_after.push_back({a.content_dirty(), b.content_dirty()});
    });
    test_run_frames(static_cast<int>(ordinary_frames), ordinary_cols,
                    ordinary_rows, nullptr, std::make_unique<AnsiRgbDriver>());
  }

 protected:
  auto on_render(Screen& screen) -> void override {
    driver().set_output(&sink);
    a.begin_frame(m_frame);
    b.begin_frame(m_frame, m_decline_clean && (m_frame == 1 || m_frame == 2));

    if (m_frame == 1) a.update(a_update);
    if (m_frame == ordinary_refusal) a.update(a_retry);
    // The retry uses the same payload, revision, geometry and collection order.
    screen.clear();
    a.draw(screen);
    b.draw(screen);
    screen.write_text(6, 1, "Q", Rgb{200, 200, 200}, Rgb{});
    if (m_reverse_order) {
      render_pixel_regions(b);
      render_pixel_regions(a);
    } else {
      render_pixel_regions(a);
      render_pixel_regions(b);
    }
    ++m_frame;
  }

  auto on_event(const Event& event) -> void override {
    if (const auto* error = std::get_if<ErrorEvent>(&event))
      errors.push_back(*error);
  }

  auto now_steady() const -> std::chrono::steady_clock::time_point override {
    return m_now;
  }

  auto wait_readable(int ms) -> bool override {
    m_now += std::chrono::milliseconds(ms);
    return false;
  }

  auto read_available(char*, int) -> int override { return 0; }

 private:
  bool m_reverse_order;
  bool m_decline_clean;
  std::size_t m_frame{};
  std::chrono::steady_clock::time_point m_now{};
};

constexpr std::string_view ordinary_half_block{"\xE2\x96\x80"};

auto check_color_pair(const tfsupport::TerminalGrid& grid, Rect region,
                      const HalfColors& colors, std::string_view display)
    -> void {
  CAPTURE(display, region.x, region.y);
  const auto rgb = [](Pixel p) {
    return (static_cast<int>(p.r) << 16) | (static_cast<int>(p.g) << 8) | p.b;
  };
  const auto& cell = grid.at(region.x, region.y);
  CHECK(cell.text == ordinary_half_block);
  CHECK(cell.display_fg() == rgb(colors[0]));
  CHECK(cell.display_bg() == rgb(colors[1]));
}

auto check_ordinary_calls(const OrdinaryCalls& calls, Rect region, int borrows,
                          std::uint64_t revision, std::uint64_t ack) -> void {
  CHECK(calls.regions == 1);
  CHECK(calls.children == 1);
  CHECK(calls.state == 1);
  CHECK(calls.placement == 1);
  CHECK(calls.encoded == borrows);
  CHECK(calls.raw == borrows);
  CHECK(calls.declined == 0);
  if (calls.raw != 0) {
    CHECK(calls.borrow_rect == region);
    CHECK(calls.preferred == Extent{1, 2});
    CHECK(calls.borrowed_revision == revision);
  }
  CHECK(calls.acknowledgements == (ack != 0 ? 1 : 0));
  if (calls.acknowledgements != 0) {
    CHECK(calls.ack_rect == region);
    CHECK(calls.ack_revision == ack);
  }
}

auto check_ordinary_overlap(bool overlap, bool reverse_order, bool decline_clean)
    -> void {
  OrdinaryOverlapApp app{overlap, reverse_order, decline_clean};
  app.run();
  REQUIRE(app.sink.frames.size() == ordinary_frames);
  REQUIRE(app.sink.accepted.size() == ordinary_frames);
  REQUIRE(app.observations.size() == ordinary_frames);
  REQUIRE(app.dirty_after.size() == ordinary_frames);

  // Ordinary ANSI observations derived from main 773f1cb2. A changes twice.
  // The second change is refused once by the sink and then retried unchanged.
  constexpr std::array a_borrows{1, 1, 0, 1, 1, 0};
  constexpr std::array b_borrows{1, 0, 0, 0, 1, 0};
  constexpr std::array a_revisions{1u, 2u, 2u, 3u, 3u, 3u};
  constexpr std::array<std::uint64_t, ordinary_frames> a_acks{1, 2, 0, 0, 3, 0};
  constexpr std::array<std::uint64_t, ordinary_frames> b_acks{1, 0, 0, 0, 0, 0};
  constexpr std::array raster_cells{2, 1, 0, 1, 2, 0};
  constexpr std::array a_colors{a_initial, a_update, a_update, a_retry, a_retry,
                                a_retry};

  tfsupport::TerminalGrid accepted{ordinary_cols, ordinary_rows};
  for (std::size_t frame = 0; frame < ordinary_frames; ++frame) {
    CAPTURE(frame);
    const auto& wire = app.sink.frames[frame];
    const bool refused = frame == ordinary_refusal;
    CHECK(app.sink.accepted[frame] == !refused);
    CHECK(app.observations[frame].output_accepted == !refused);
    CHECK(app.observations[frame].bytes.total() == wire.size());
    CHECK(tfsupport::count_of(wire, ordinary_half_block) == raster_cells[frame]);
    if (frame == 2 || frame == 5) CHECK(wire.empty());

    // Decode the attempt against the previously accepted terminal state,
    // including its cursor and rendition. Commit the decoded copy on success.
    auto attempted = accepted;
    attempted.feed(wire);
    if (app.sink.accepted[frame]) accepted = attempted;
    const bool b_wins = overlap && !reverse_order &&
                        (frame == 0 || frame > ordinary_refusal);
    const auto& attempted_at_a = b_wins ? b_initial : a_colors[frame];
    check_color_pair(attempted, app.a.rect(), attempted_at_a, "attempted");
    check_color_pair(accepted, app.a.rect(),
                     refused ? a_update : attempted_at_a, "accepted");
    if (!overlap) {
      check_color_pair(attempted, app.b.rect(), b_initial, "attempted");
      check_color_pair(accepted, app.b.rect(), b_initial, "accepted");
    }
    CHECK(attempted.at(6, 1).text == "Q");
    CHECK(accepted.at(6, 1).text == "Q");

    {
      INFO("producer A");
      check_ordinary_calls(app.a.calls(frame), app.a.rect(), a_borrows[frame],
                           a_revisions[frame], a_acks[frame]);
    }
    {
      INFO("producer B");
      check_ordinary_calls(app.b.calls(frame), app.b.rect(), b_borrows[frame],
                           1, b_acks[frame]);
    }
    CHECK(app.dirty_after[frame][0] == refused);
    CHECK_FALSE(app.dirty_after[frame][1]);
  }

  CHECK(app.errors.size() == 1);
  CHECK(std::ranges::count_if(app.errors, [](const ErrorEvent& error) {
          return error.source == "recovery-sink" &&
                 error.severity == Severity::Warning;
        }) == 1);
}

} // namespace

TEST_CASE("ordinary ANSI persistent overlap keeps main's frame behavior",
          "[pixelsurface][app][ansi][ordinary-ansi-418]") {
  SECTION("overlap A then B") { check_ordinary_overlap(true, false, false); }
  SECTION("overlap B then A") { check_ordinary_overlap(true, true, false); }
  SECTION("disjoint A then B") { check_ordinary_overlap(false, false, false); }
  SECTION("disjoint B then A") { check_ordinary_overlap(false, true, false); }
  SECTION("overlap A then B with clean B declining update and repeat borrows") {
    check_ordinary_overlap(true, false, true);
  }
}

namespace {

constexpr Rect force_target{0, 0, 1, 1};
constexpr std::size_t force_replay_frame = 2;

struct ForceDraws {
  int target_text{};
  int withheld_text{};
  int images{};
  int target_text_before_image{};
};

// A non-resident, two-cell test protocol. The first cell takes a space, the
// authored "A", or an image marker. The second takes "0" or "1".
class ForceWitnessDriver final : public TerminalDriver {
 public:
  bool withhold_target{};
  std::vector<ForceDraws> draws;

  auto init() -> std::expected<void, ErrorEvent> override { return {}; }
  auto capabilities() const noexcept -> Capabilities override {
    return {.truecolor = true};
  }
  auto preferred_pixel_extent(Rect cells) const noexcept -> Extent override {
    return {cells.w, 2 * cells.h};
  }

  auto draw_text(int x, int y, std::string_view text, Rgb, Rgb, Attr)
      -> void override {
    REQUIRE(y == 0);
    if (x == force_target.x) {
      REQUIRE((text == " " || text == "A"));
      ++m_draws.target_text;
      if (withhold_target) {
        ++m_draws.withheld_text;
        return;
      }
    } else {
      REQUIRE(x == 1);
      REQUIRE((text == "0" || text == "1"));
    }
    m_wire += text;
  }

  auto draw_image(Rect cells, const Image& image)
      -> std::expected<void, ErrorEvent> override {
    CHECK(cells == force_target);
    CHECK(Extent{image.width(), image.height()} == Extent{1, 2});
    CHECK(std::ranges::equal(image.pixels(), a_initial));
    ++m_draws.images;
    m_draws.target_text_before_image = m_draws.target_text;
    m_wire += 'I';
    tally_image_transmit(1);
    return {};
  }

  auto flush() -> void override {
    (void)emit_frame(m_wire);
    draws.push_back(m_draws);
    m_draws = {};
    m_wire.clear();
  }

 private:
  ForceDraws m_draws;
  std::string m_wire;
};

class ForceWitnessApp final : public App {
 public:
  OrdinaryRaster target{force_target, "A", a_initial};
  RecoverySink sink;
  std::vector<FrameObservation> observations;
  std::vector<bool> dirty_after;
  std::size_t rendered{};

  auto run(bool withhold_replay_text, int frames) -> const ForceWitnessDriver& {
    auto selected = std::make_unique<ForceWitnessDriver>();
    m_selected = selected.get();
    CHECK(m_selected->max_pinned_images() == 0);
    m_withhold_replay_text = withhold_replay_text;
    set_clock(&m_clock);
    set_frame_observer([this](const FrameObservation& observation) {
      observations.push_back(observation);
      dirty_after.push_back(target.content_dirty());
    });
    test_run_frames(frames, 2, 1, nullptr, std::move(selected));
    return *m_selected;
  }

 protected:
  auto on_render(Screen& screen) -> void override {
    driver().set_output(&sink);
    m_selected->withhold_target =
        m_withhold_replay_text && rendered == force_replay_frame;
    target.begin_frame(rendered);
    screen.clear();
    target.draw(screen);
    screen.write_text(1, 0, rendered == 0 ? "0" : "1", {}, {});
    render_pixel_regions(target);
    ++rendered;
  }

 private:
  ForceWitnessDriver* m_selected{};
  bool m_withhold_replay_text{};
  SyntheticClock m_clock;
};

// Decode only bytes that reached ByteSink::write. Keep the attempted state
// separate so a refused replay cannot advance the committed raster's frame.
struct ForceDisplay {
  char target{};
  char neighbor{};
  std::optional<std::size_t> raster_frame;

  auto apply(std::string_view wire, std::size_t frame) -> void {
    for (const char byte : wire) {
      if (byte == '0' || byte == '1') {
        neighbor = byte;
      } else {
        REQUIRE((byte == ' ' || byte == 'A' || byte == 'I'));
        target = byte;
        if (byte == 'I')
          raster_frame = frame;
        else
          raster_frame.reset();
      }
    }
  }
};

struct ForceExpectedFrame {
  std::string_view wire;
  int target_text_attempts;
  int target_writes_before_image;
  int image_draws;
  bool accepted;
  char target_before_image;
  std::size_t committed_raster_frame;
  char committed_neighbor;
  bool isolated_replay{};
};

auto check_force_witness(bool withhold_replay_text, bool refuse_neighbor,
                         const ForceExpectedFrame& replay) -> void {
  ForceWitnessApp app;
  app.sink.refused.clear();
  if (refuse_neighbor) app.sink.refused.push_back(1);
  if (!replay.accepted) app.sink.refused.push_back(force_replay_frame);
  std::vector<ForceExpectedFrame> frames{
      {" 0I", 1, 1, 1, true, ' ', 0, '0'},
      {"1", 0, 0, 0, !refuse_neighbor, 'I', 0, refuse_neighbor ? '0' : '1'},
      replay,
  };
  // Stop at the replay in the refusal control. The other runs include an
  // extra identical frame to prove the target and neighbor have gone quiet.
  if (replay.accepted)
    frames.push_back({"", 0, 0, 0, true, 'I', replay.committed_raster_frame, '1'});
  const auto& driver =
      app.run(withhold_replay_text, static_cast<int>(frames.size()));
  REQUIRE(app.rendered == frames.size());
  REQUIRE(app.sink.frames.size() == frames.size());
  REQUIRE(app.sink.accepted.size() == frames.size());
  REQUIRE(driver.draws.size() == frames.size());
  REQUIRE(app.observations.size() == frames.size());
  REQUIRE(app.dirty_after.size() == frames.size());

  ForceDisplay committed;
  for (std::size_t frame = 0; frame < frames.size(); ++frame) {
    CAPTURE(frame);
    const auto& want = frames[frame];
    const auto& draws = driver.draws[frame];
    const auto& observation = app.observations[frame];
    const std::string_view wire = app.sink.frames[frame];
    const bool accepted = app.sink.accepted[frame];
    CHECK(wire == want.wire);
    CHECK(accepted == want.accepted);
    CHECK(observation.output_accepted == accepted);
    CHECK(observation.bytes.total() == wire.size());
    CHECK(draws.target_text == want.target_text_attempts);
    CHECK(draws.images == want.image_draws);
    CHECK(draws.withheld_text ==
          (frame == force_replay_frame && withhold_replay_text
               ? draws.target_text
               : 0));
    if (draws.images != 0)
      CHECK(draws.target_text_before_image == want.target_text_attempts);

    const auto image_writes = std::ranges::count(wire, 'I');
    CHECK(image_writes == want.image_draws);
    CHECK(observation.bytes.image_transmit ==
          static_cast<std::uint64_t>(image_writes));
    const auto image_at = wire.find('I');
    const auto prefix = wire.substr(0, image_at);
    const auto target_writes_before_image =
        std::ranges::count(prefix, ' ') + std::ranges::count(prefix, 'A');
    CHECK(target_writes_before_image == want.target_writes_before_image);

    auto attempted = committed;
    attempted.apply(prefix, frame);
    const char target_before_image = attempted.target;
    CHECK(target_before_image == want.target_before_image);
    if (image_at != std::string_view::npos)
      attempted.apply(wire.substr(image_at), frame);
    if (accepted) committed = attempted;
    CHECK(committed.target == 'I');
    CHECK(committed.raster_frame == want.committed_raster_frame);
    CHECK(committed.neighbor == want.committed_neighbor);

    const bool isolated_replay = frame == force_replay_frame && accepted &&
                                 image_writes == 1 &&
                                 target_writes_before_image == 0 &&
                                 target_before_image == 'I';
    CHECK(isolated_replay == want.isolated_replay);
    check_ordinary_calls(app.target.calls(frame), force_target, want.image_draws,
                         1, frame == 0 ? 1 : 0);
    CHECK_FALSE(app.dirty_after[frame]);
  }
}

} // namespace

TEST_CASE("refused neighbor forces clean raster replay without a target write",
          "[pixelsurface][app][refusal][force-witness-418]") {
  SECTION("filtered replay after neighbor refusal") {
    check_force_witness(true, true, {"1I", 1, 0, 1, true, 'I', 2, '1', true});
  }
  SECTION("full cell repair after neighbor refusal") {
    check_force_witness(false, true, {" 1I", 1, 1, 1, true, ' ', 2, '1'});
  }
  SECTION("filtered replay after neighbor acceptance") {
    check_force_witness(true, false, {"", 0, 0, 0, true, 'I', 0, '1'});
  }
  SECTION("sink refuses the filtered replay") {
    check_force_witness(true, true, {"1I", 1, 0, 1, false, 'I', 0, '0'});
  }
}
