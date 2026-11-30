#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include "support/apc.hpp"
#include "support/image.hpp"
#include "termforge/drivers/kitty_driver.hpp"

using namespace termforge;

TEST_CASE("pinned: either axis independently refuses a partial-edit overrun",
          "[pinned][kitty][edit][failure][mutation-boundary]") {
  struct Boundary {
    Extent block;
    PixelPoint outside;
    PixelPoint inside;
  };
  const Boundary boundaries[] = {{{2, 1}, {3, 0}, {2, 0}},
                                 {{1, 2}, {0, 3}, {0, 2}}};

  for (const auto& boundary : boundaries) {
    DYNAMIC_SECTION("block " << boundary.block.w << "x" << boundary.block.h) {
      KittyDriver driver;
      std::string wire;
      driver.set_output(&wire);
      const auto pin =
          driver.pin_image(tfsupport::solid(4, 4, Pixel{1, 2, 3, 255}));
      REQUIRE(pin);
      driver.flush();
      const auto resident = driver.residency();
      REQUIRE(resident == ImageResidency{0, 1, 64});
      const auto status = driver.pinned_image_status(*pin);
      REQUIRE(status.valid);
      REQUIRE(status.content_ready);
      wire.clear();

      const auto block = tfsupport::solid(boundary.block.w, boundary.block.h,
                                          Pixel{9, 8, 7, 128});
      const auto refused = driver.edit_pinned(*pin, boundary.outside, block,
                                              ImageComposition::Overwrite);
      REQUIRE_FALSE(refused);
      CHECK(refused.error().severity == Severity::Warning);
      CHECK(driver.residency() == resident);
      CHECK(driver.pinned_image_status(*pin) == status);
      driver.flush();
      CHECK(wire.empty());
      CHECK(driver.last_frame_bytes().total() == 0);
      CHECK(driver.residency() == resident);
      CHECK(driver.pinned_image_status(*pin) == status);

      // The immediately adjacent block fits exactly against the same edge.
      REQUIRE(driver.edit_pinned(*pin, boundary.inside, block,
                                 ImageComposition::Overwrite));
      CHECK(driver.residency() == resident);
      driver.flush();
      const auto commands = tfsupport::apcs(wire);
      REQUIRE(commands.size() == 1);
      CHECK(tfsupport::key_value(commands[0], "a") == "f");
      CHECK(tfsupport::key_value(commands[0], "r") == "1");
      CHECK(tfsupport::key_value(commands[0], "i") == std::to_string(pin->id));
      CHECK(tfsupport::key_value(commands[0], "x") ==
            std::to_string(boundary.inside.x));
      CHECK(tfsupport::key_value(commands[0], "y") ==
            std::to_string(boundary.inside.y));
      CHECK(tfsupport::key_value(commands[0], "s") ==
            std::to_string(boundary.block.w));
      CHECK(tfsupport::key_value(commands[0], "v") ==
            std::to_string(boundary.block.h));
      CHECK(tfsupport::key_value(commands[0], "X") == "1");
      CHECK(tfsupport::reassemble(wire) ==
            std::vector<std::byte>{std::byte{9}, std::byte{8}, std::byte{7},
                                   std::byte{128}, std::byte{9}, std::byte{8},
                                   std::byte{7}, std::byte{128}});
      CHECK(driver.residency() == ImageResidency{0, 1, 72});
      CHECK(driver.pinned_image_status(*pin).content_ready);
    }
  }
}

TEST_CASE("pinned: a refused encoded edit preserves the resident content",
          "[pinned][kitty][edit][failure]") {
  KittyDriver driver;
  std::string wire;
  driver.set_output(&wire);
  const auto original = tfsupport::solid(4, 3, Pixel{1, 2, 3, 255});
  const auto pin = driver.pin_image(original);
  REQUIRE(pin);
  constexpr Rect placement{1, 2, 2, 2};
  REQUIRE(driver.draw_pinned(placement, *pin));
  driver.flush();
  const auto paid = driver.total_bytes();
  REQUIRE(paid.image_transmit > 0);
  REQUIRE(paid.image_edit > 0);
  REQUIRE(paid.total() == wire.size());
  const auto status = driver.pinned_image_status(*pin);
  const auto resident = driver.residency();
  wire.clear();

  const std::vector<std::byte> bytes(6, std::byte{0x2a});
  const EncodedImage block{ImageFormat::Rgb24, bytes, Extent{1, 2}};
  const auto refused = driver.edit_pinned(*pin, PixelPoint{3, 2}, block,
                                          ImageComposition::Overwrite);
  REQUIRE_FALSE(refused);
  CHECK(refused.error().severity == Severity::Warning);
  CHECK(refused.error().message ==
        "edit_pinned: 1x2 block at 3,2 is outside the pinned 4x3 image");

  // Replacement in the same frame sees any content change staged by the edit.
  REQUIRE(driver.replace_pinned(*pin, original));
  REQUIRE(driver.retain_pinned(placement, *pin));
  driver.flush();
  CHECK(wire.empty());
  CHECK(driver.last_frame_bytes().total() == 0);
  CHECK(driver.pinned_image_status(*pin) == status);
  CHECK(driver.residency() == resident);
  const auto cumulative = driver.total_bytes();
  CHECK(cumulative.cells == paid.cells);
  CHECK(cumulative.image_transmit == paid.image_transmit);
  CHECK(cumulative.image_edit == paid.image_edit);
}

TEST_CASE("pinned: a partial edit meters only its APC after preceding text",
          "[pinned][kitty][edit][bytes][mutation-boundary]") {
  KittyDriver driver;
  std::string wire;
  driver.set_output(&wire);
  const auto pin =
      driver.pin_image(tfsupport::solid(4, 4, Pixel{1, 2, 3, 255}));
  REQUIRE(pin);
  driver.flush();
  const auto upload_bytes = wire.size();
  REQUIRE(upload_bytes > 0);
  const auto upload = tfsupport::apcs(wire);
  REQUIRE(upload.size() == 1);
  REQUIRE(tfsupport::key_value(upload[0], "a") == "t");
  wire.clear();

  driver.draw_text(2, 3, "AB", Rgb{1, 2, 3}, Rgb{4, 5, 6}, Attr::None);
  const Image block{1, 1, {Pixel{9, 8, 7, 128}}};
  REQUIRE(driver.edit_pinned(*pin, PixelPoint{1, 1}, block,
                             ImageComposition::Overwrite));
  constexpr auto max = std::numeric_limits<int>::max();
  for (const auto offset :
       {PixelPoint{0, -1}, PixelPoint{max, 0}, PixelPoint{0, max}}) {
    CAPTURE(offset.x, offset.y);
    const auto refused =
        driver.edit_pinned(*pin, offset, block, ImageComposition::Overwrite);
    REQUIRE_FALSE(refused);
    CHECK(refused.error().severity == Severity::Warning);
  }
  driver.flush();

  const auto commands = tfsupport::apcs(wire);
  REQUIRE(commands.size() == 1);
  CHECK(tfsupport::key_value(commands[0], "a") == "f");
  CHECK(tfsupport::key_value(commands[0], "r") == "1");
  CHECK(tfsupport::key_value(commands[0], "X") == "1");
  CHECK(tfsupport::key_value(commands[0], "x") == "1");
  CHECK(tfsupport::key_value(commands[0], "y") == "1");
  CHECK(tfsupport::key_value(commands[0], "s") == "1");
  CHECK(tfsupport::key_value(commands[0], "v") == "1");
  CHECK(tfsupport::reassemble(wire) ==
        std::vector<std::byte>{std::byte{9}, std::byte{8}, std::byte{7},
                               std::byte{128}});

  const auto begin = wire.find("\033_G");
  REQUIRE(begin != std::string::npos);
  const auto end = wire.find("\033\\", begin);
  REQUIRE(end != std::string::npos);
  const auto edit_bytes = end + 2 - begin;
  const auto cell_bytes = wire.size() - edit_bytes;
  REQUIRE(cell_bytes > 0);
  CHECK(wire.substr(0, begin).find("AB") != std::string::npos);
  const auto metered = driver.last_frame_bytes();
  CHECK(metered.image_edit == edit_bytes);
  CHECK(metered.image_transmit == 0);
  CHECK(metered.cells == cell_bytes);
  CHECK(metered.total() == wire.size());
  CHECK(driver.residency() == ImageResidency{0, 1, 68});

  wire.clear();
  driver.flush();
  CHECK(wire.empty());
  CHECK(driver.last_frame_bytes().total() == 0);
  const auto cumulative = driver.total_bytes();
  CHECK(cumulative.image_transmit == upload_bytes);
  CHECK(cumulative.image_edit == edit_bytes);
  CHECK(cumulative.cells == cell_bytes);
}

TEST_CASE("pinned: text, an upload, and two partial edits have separate meters",
          "[pinned][kitty][edit][bytes]") {
  KittyDriver driver;
  std::string wire;
  driver.set_output(&wire);
  const auto root =
      driver.pin_image(tfsupport::solid(4, 4, Pixel{1, 2, 3, 255}));
  REQUIRE(root);
  driver.flush();
  const auto root_bytes = wire.size();
  REQUIRE(driver.last_frame_bytes().image_transmit == root_bytes);
  REQUIRE(root_bytes > 0);
  wire.clear();

  const Image first{1, 1, {Pixel{9, 8, 7, 128}}};
  REQUIRE(driver.edit_pinned(*root, PixelPoint{0, 0}, first,
                             ImageComposition::AlphaBlend));
  driver.draw_text(2, 3, "meter text", Rgb{1, 2, 3}, Rgb{4, 5, 6}, Attr::None);
  const auto other =
      driver.pin_image(tfsupport::solid(3, 2, Pixel{3, 2, 1, 255}));
  REQUIRE(other);
  REQUIRE(other->id != root->id);
  const auto second = tfsupport::solid(2, 2, Pixel{7, 8, 9, 255});
  REQUIRE(driver.edit_pinned(*root, PixelPoint{2, 2}, second,
                             ImageComposition::Overwrite));
  driver.flush();

  const auto commands = tfsupport::apcs(wire);
  REQUIRE(commands.size() == 3);
  CHECK(tfsupport::key_value(commands[0], "a") == "f");
  CHECK(tfsupport::key_value(commands[0], "i") == std::to_string(root->id));
  CHECK(tfsupport::key_value(commands[1], "a") == "t");
  CHECK(tfsupport::key_value(commands[1], "i") == std::to_string(other->id));
  CHECK(tfsupport::key_value(commands[2], "a") == "f");
  CHECK(tfsupport::key_value(commands[2], "i") == std::to_string(root->id));
  REQUIRE(wire.find("meter text") != std::string::npos);

  const auto apc_bytes = [](const tfsupport::Apc& command) {
    REQUIRE(command.has_payload);
    // ESC _ G, key list, semicolon, data, ESC backslash.
    return command.keys.size() + command.payload.size() + 6;
  };
  const auto edit_bytes = apc_bytes(commands[0]) + apc_bytes(commands[2]);
  const auto transmit_bytes = apc_bytes(commands[1]);
  REQUIRE(wire.size() > edit_bytes + transmit_bytes);
  const auto cell_bytes = wire.size() - edit_bytes - transmit_bytes;

  const auto frame = driver.last_frame_bytes();
  CHECK(frame.image_edit == edit_bytes);
  CHECK(frame.image_transmit == transmit_bytes);
  CHECK(frame.cells == cell_bytes);
  const auto cumulative = driver.total_bytes();
  CHECK(cumulative.image_edit == edit_bytes);
  CHECK(cumulative.image_transmit == root_bytes + transmit_bytes);
  CHECK(cumulative.cells == cell_bytes);
}
