#include <catch2/catch_test_macros.hpp>

#include <expected>
#include <span>
#include <string>
#include <string_view>

#include "support/terminal_grid.hpp"
#include "termforge/core/byte_sink.hpp"
#include "termforge/drivers/ansi_rgb_driver.hpp"

namespace {

using namespace termforge;

constexpr Attr kTextAttrs = Attr::Bold | Attr::Dim | Attr::Italic |
                            Attr::Underline | Attr::Reverse | Attr::Strike;
constexpr Rgb kTextFg{0x12, 0x34, 0x56};
constexpr Rgb kTextBg{0x65, 0x43, 0x21};
constexpr Rect kImageCell{1, 0, 1, 1};
constexpr std::string_view kUpperHalfBlock = "\xE2\x96\x80";

class TerminalSink final : public ByteSink {
 public:
  auto write(std::span<const char> bytes)
      -> std::expected<void, ErrorEvent> override {
    if (refuse) {
      return std::unexpected{
          ErrorEvent{Severity::Error, "sink", "frame refused"}};
    }
    last_write.assign(bytes.data(), bytes.size());
    terminal.feed(last_write);
    return {};
  }

  tfsupport::TerminalGrid terminal{4, 1};
  bool refuse{false};
  std::string last_write;
};

void check_styled_text(const tfsupport::TerminalCell& cell,
                       std::string_view text) {
  CHECK(cell.text == text);
  CHECK(cell.attrs == kTextAttrs);
  CHECK(cell.display_fg() == 0x654321);
  CHECK(cell.display_bg() == 0x123456);
}

} // namespace

TEST_CASE("AnsiRgbDriver: raster isolates text rendition (#413)",
          "[drivers][image][raster-style]") {
  TerminalSink sink;
  AnsiRgbDriver driver;
  driver.set_output(&sink);
  const Image image{1, 2, {Pixel{255, 0, 0, 255}, Pixel{0, 0, 255, 255}}};
  // App presents text cells before drawing its image regions.
  driver.draw_text(0, 0, "A", kTextFg, kTextBg, kTextAttrs);

  SECTION("styled text earlier in the same frame") {
    // Both draws stay queued for the same write.
  }
  SECTION("styled text in the previous accepted frame") {
    driver.flush();
    check_styled_text(sink.terminal.at(0, 0), "A");
  }
  SECTION("an intervening write that would clear the style is refused") {
    driver.flush();
    check_styled_text(sink.terminal.at(0, 0), "A");

    sink.refuse = true;
    driver.draw_text(3, 0, "X", kTextFg, kTextBg, Attr::None);
    driver.flush();
    const auto error = driver.take_output_error();
    REQUIRE(error.has_value());
    CHECK(error->source == "sink");
    CHECK(sink.terminal.at(3, 0).text == " ");
    sink.refuse = false;
  }

  REQUIRE(driver.draw_image(kImageCell, image).has_value());
  driver.draw_text(2, 0, "B", kTextFg, kTextBg, kTextAttrs);
  driver.flush();

  check_styled_text(sink.terminal.at(0, 0), "A");
  const auto& block = sink.terminal.at(1, 0);
  REQUIRE(block.text == kUpperHalfBlock);
  const auto first_block = sink.last_write.find(kUpperHalfBlock);
  REQUIRE(first_block != std::string::npos);
  REQUIRE(first_block == sink.last_write.rfind(kUpperHalfBlock));
  CHECK(block.attrs == Attr::None);
  CHECK(block.display_fg() == 0xff0000); // Authored upper half.
  CHECK(block.display_bg() == 0x0000ff); // Authored lower half.
  check_styled_text(sink.terminal.at(2, 0), "B");
}

TEST_CASE(
    "AnsiRgbDriver: translucent raster leaves text rendition alone (#413)",
    "[drivers][image][raster-style]") {
  TerminalSink sink;
  AnsiRgbDriver driver;
  driver.set_output(&sink);
  const Image image{1, 2, {Pixel{255, 0, 0, 255}, Pixel{0, 0, 255, 128}}};
  driver.draw_text(0, 0, "A", kTextFg, kTextBg, kTextAttrs);
  driver.flush();
  check_styled_text(sink.terminal.at(0, 0), "A");

  const auto result = driver.draw_image(kImageCell, image);
  REQUIRE_FALSE(result.has_value());
  CHECK(result.error().severity == Severity::Warning);
  driver.flush();
  CHECK(sink.last_write.empty());
  CHECK(sink.terminal.at(1, 0).text == " ");

  driver.draw_text(2, 0, "B", kTextFg, kTextBg, kTextAttrs);
  driver.flush();
  check_styled_text(sink.terminal.at(2, 0), "B");
}
