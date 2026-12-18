#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <cstdint>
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

TEST_CASE("pinned: an opaque edit can retry after bounds and terminal refusal",
          "[pinned][kitty][edit][failure][reply]") {
  KittyDriver driver;
  std::string wire;
  driver.set_output(&wire);
  const auto pin =
      driver.pin_image(tfsupport::solid(4, 3, Pixel{1, 2, 3, 255}));
  REQUIRE(pin);
  driver.flush();
  const auto before = driver.pinned_image_status(*pin);
  REQUIRE(before.content_ready);
  REQUIRE_FALSE(before.update_pending);
  const auto resident = driver.residency();
  REQUIRE(resident == ImageResidency{0, 1, 48});
  wire.clear();

  // Opaque payloads are passed through to the terminal for decoding.
  const std::vector payload{std::byte{0x89}, std::byte{0x50}, std::byte{0x4e}};
  const EncodedImage block{ImageFormat::Png, payload, Extent{2, 2}};
  const auto refused = driver.edit_pinned(*pin, PixelPoint{3, 1}, block,
                                          ImageComposition::AlphaBlend);
  REQUIRE_FALSE(refused);
  CHECK(refused.error().severity == Severity::Warning);
  CHECK(driver.pinned_image_status(*pin) == before);

  // The block fits exactly at (2, 1) and can be queued in the same frame.
  REQUIRE(driver.edit_pinned(*pin, PixelPoint{2, 1}, block,
                             ImageComposition::AlphaBlend));
  const auto queued = driver.pinned_image_status(*pin);
  CHECK(queued.update_pending);
  CHECK(queued.content_ready);
  CHECK(queued.content_revision == before.content_revision);
  CHECK(driver.residency() == resident);
  const auto busy = driver.edit_pinned(*pin, PixelPoint{1, 1}, block,
                                       ImageComposition::AlphaBlend);
  REQUIRE_FALSE(busy);
  CHECK(busy.error().severity == Severity::Warning);
  CHECK(driver.pinned_image_status(*pin) == queued);
  driver.flush();
  const auto commands = tfsupport::apcs(wire);
  REQUIRE(commands.size() == 1);
  CHECK(tfsupport::key_value(commands[0], "a") == "f");
  CHECK(tfsupport::key_value(commands[0], "i") == std::to_string(pin->id));
  CHECK(tfsupport::key_value(commands[0], "x") == "2");
  CHECK(tfsupport::key_value(commands[0], "y") == "1");
  CHECK(tfsupport::key_value(commands[0], "q") == "0");
  CHECK(tfsupport::reassemble(wire) == payload);
  const auto metered = driver.last_frame_bytes();
  CHECK(metered.image_edit == wire.size());
  CHECK(metered.image_transmit == 0);
  CHECK(metered.cells == 0);
  const auto pending = driver.pinned_image_status(*pin);
  CHECK(pending.update_pending);
  CHECK(pending.content_revision == before.content_revision);

  // A terminal rejection rolls back content and residency after the bytes
  // were sent. The next attempt must send the complete edit again.
  const auto first_edit = wire;
  driver.consume_reply(TerminalReply{pin->id, std::nullopt, "EINVAL"});
  const auto events = driver.take_driver_events();
  REQUIRE(events.size() == 1);
  CHECK(events.front().severity == Severity::Warning);
  CHECK(driver.pinned_image_status(*pin) == before);
  CHECK(driver.residency() == resident);
  CHECK(driver.total_bytes().image_edit == first_edit.size());

  wire.clear();
  REQUIRE(driver.edit_pinned(*pin, PixelPoint{2, 1}, block,
                             ImageComposition::AlphaBlend));
  driver.flush();
  CHECK(wire == first_edit);
  CHECK(driver.last_frame_bytes().image_edit == wire.size());
  CHECK(driver.total_bytes().image_edit == first_edit.size() + wire.size());
  CHECK(driver.pinned_image_status(*pin).update_pending);

  driver.consume_reply(TerminalReply{pin->id, std::nullopt, "OK"});
  const auto accepted = driver.pinned_image_status(*pin);
  CHECK_FALSE(accepted.update_pending);
  CHECK(accepted.content_ready);
  CHECK(accepted.content_revision == before.content_revision + 1);
  CHECK(driver.residency() == ImageResidency{0, 1, 51});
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

TEST_CASE("pinned: partial edit metering at the Kitty chunk limit",
          "[pinned][kitty][edit][bytes]") {
  struct Boundary {
    int width;
    std::size_t chunks;
    std::size_t final_payload;
  };
  // 768 RGBA pixels encode to 4096 bytes. One more pixel needs another APC.
  const Boundary boundaries[] = {{768, 1, 4096}, {769, 2, 8}};
  constexpr int root_width = 769;

  for (const auto& boundary : boundaries) {
    DYNAMIC_SECTION(boundary.width << " pixels") {
      KittyDriver driver;
      std::string wire;
      driver.set_output(&wire);
      const auto pin = driver.pin_image(
          tfsupport::solid(root_width, 2, Pixel{1, 2, 3, 255}));
      REQUIRE(pin);
      driver.flush();
      wire.clear();

      auto block = tfsupport::solid(boundary.width, 1, Pixel{9, 8, 7, 128});
      block.pixels().back() = Pixel{17, 19, 23, 127};
      const PixelPoint edge{root_width - boundary.width, 1};
      REQUIRE(
          driver.edit_pinned(*pin, edge, block, ImageComposition::Overwrite));
      driver.draw_text(2, 3, "after edit", Rgb{1, 2, 3}, Rgb{4, 5, 6},
                       Attr::None);
      driver.flush();

      const auto commands = tfsupport::apcs(wire);
      REQUIRE(commands.size() == boundary.chunks);
      CHECK(commands.front().payload.size() == 4096);
      CHECK(commands.back().payload.size() == boundary.final_payload);
      CHECK(tfsupport::key_value(commands.front(), "i") ==
            std::to_string(pin->id));
      CHECK(tfsupport::key_value(commands.front(), "x") ==
            std::to_string(edge.x));
      CHECK(tfsupport::key_value(commands.front(), "y") == "1");

      std::size_t edit_bytes = 0;
      for (std::size_t i = 0; i < commands.size(); ++i) {
        CAPTURE(i);
        const auto& command = commands[i];
        REQUIRE(command.has_payload);
        CHECK(tfsupport::key_value(command, "a") == "f");
        CHECK(tfsupport::key_value(command, "r") == "1");
        CHECK(tfsupport::key_value(command, "m") ==
              (i + 1 < commands.size() ? "1" : "0"));
        // ESC _ G, semicolon, and ESC backslash surround the keys and payload.
        edit_bytes += command.keys.size() + command.payload.size() + 6;
      }
      const auto raw = std::as_bytes(block.pixels());
      CHECK(tfsupport::reassemble(wire) ==
            std::vector<std::byte>{raw.begin(), raw.end()});

      REQUIRE(wire.find("after edit") != std::string::npos);
      REQUIRE(wire.size() > edit_bytes);
      const auto frame = driver.last_frame_bytes();
      CHECK(frame.image_edit == edit_bytes);
      CHECK(frame.image_transmit == 0);
      CHECK(frame.cells == wire.size() - edit_bytes);
    }
  }
}

TEST_CASE("pinned: root replacement and partial edit use different meters",
          "[pinned][kitty][edit][bytes]") {
  KittyDriver driver;
  std::string wire;
  driver.set_output(&wire);
  const auto pin =
      driver.pin_image(tfsupport::solid(3, 2, Pixel{1, 2, 3, 255}));
  REQUIRE(pin);
  driver.flush();
  const auto initial_bytes = wire.size();
  REQUIRE(initial_bytes > 0);
  wire.clear();

  const auto replacement = tfsupport::solid(3, 2, Pixel{4, 5, 6, 255});
  const Image block{1, 1, {Pixel{9, 8, 7, 128}}};
  REQUIRE(driver.replace_pinned(*pin, replacement));
  REQUIRE(driver.edit_pinned(*pin, PixelPoint{2, 1}, block,
                             ImageComposition::AlphaBlend));
  driver.flush();

  const auto commands = tfsupport::apcs(wire);
  REQUIRE(commands.size() == 2);
  for (const auto& command : commands) {
    REQUIRE(command.has_payload);
    CHECK(tfsupport::key_value(command, "a") == "f");
    CHECK(tfsupport::key_value(command, "i") == std::to_string(pin->id));
    CHECK(tfsupport::key_value(command, "r") == "1");
  }
  CHECK(tfsupport::key_value(commands[0], "s") == "3");
  CHECK(tfsupport::key_value(commands[0], "v") == "2");
  CHECK_FALSE(tfsupport::has_key(commands[0], "x"));
  CHECK_FALSE(tfsupport::has_key(commands[0], "y"));
  CHECK(tfsupport::key_value(commands[1], "s") == "1");
  CHECK(tfsupport::key_value(commands[1], "v") == "1");
  CHECK(tfsupport::key_value(commands[1], "x") == "2");
  CHECK(tfsupport::key_value(commands[1], "y") == "1");
  CHECK(tfsupport::b64_decode(commands[1].payload) ==
        std::vector<std::byte>{std::byte{9}, std::byte{8}, std::byte{7},
                               std::byte{128}});

  REQUIRE(wire.starts_with("\033_G"));
  const auto replacement_end = wire.find("\033\\");
  REQUIRE(replacement_end != std::string::npos);
  const auto replacement_bytes = replacement_end + 2;
  REQUIRE(wire.find("\033_G", replacement_bytes) == replacement_bytes);
  REQUIRE(wire.find("\033\\", replacement_bytes) == wire.size() - 2);
  const auto edit_bytes = wire.size() - replacement_bytes;
  const auto frame = driver.last_frame_bytes();
  CHECK(frame.image_transmit == replacement_bytes);
  CHECK(frame.image_edit == edit_bytes);
  CHECK(frame.cells == 0);
  const auto cumulative = driver.total_bytes();
  CHECK(cumulative.image_transmit == initial_bytes + replacement_bytes);
  CHECK(cumulative.image_edit == edit_bytes);
  CHECK(cumulative.cells == 0);
}

TEST_CASE("pinned: an edit updates a shared root without disturbing placements",
          "[pinned][kitty][edit][bytes]") {
  KittyDriver driver;
  std::string wire;
  driver.set_output(&wire);
  const auto pin =
      driver.pin_image(tfsupport::solid(4, 3, Pixel{1, 2, 3, 255}));
  REQUIRE(pin);
  constexpr Rect first{0, 0, 2, 2};
  constexpr Rect second{4, 0, 2, 2};
  REQUIRE(driver.draw_pinned(first, *pin));
  REQUIRE(driver.draw_pinned(second, *pin));
  driver.flush();
  const auto placements = tfsupport::placements(wire);
  REQUIRE(placements.size() == 2);
  REQUIRE(tfsupport::key_value(placements[0], "p") !=
          tfsupport::key_value(placements[1], "p"));
  const auto initial = driver.total_bytes();
  wire.clear();

  const Image block{1, 1, {Pixel{9, 8, 7, 128}}};
  REQUIRE(driver.retain_pinned(first, *pin));
  REQUIRE(driver.edit_pinned(*pin, PixelPoint{3, 2}, block,
                             ImageComposition::Overwrite));
  REQUIRE(driver.retain_pinned(second, *pin));
  driver.flush();

  const auto commands = tfsupport::apcs(wire);
  REQUIRE(commands.size() == 1);
  CHECK(tfsupport::key_value(commands[0], "a") == "f");
  CHECK(tfsupport::key_value(commands[0], "i") == std::to_string(pin->id));
  CHECK(tfsupport::key_value(commands[0], "r") == "1");
  CHECK(tfsupport::key_value(commands[0], "x") == "3");
  CHECK(tfsupport::key_value(commands[0], "y") == "2");
  CHECK(tfsupport::reassemble(wire) ==
        std::vector<std::byte>{std::byte{9}, std::byte{8}, std::byte{7},
                               std::byte{128}});
  REQUIRE_FALSE(wire.empty());
  const auto edit_bytes = wire.size();
  CHECK(driver.last_frame_bytes().image_edit == edit_bytes);
  CHECK(driver.last_frame_bytes().image_transmit == 0);
  CHECK(driver.last_frame_bytes().cells == 0);
  CHECK(driver.total_bytes().image_transmit == initial.image_transmit);
  CHECK(driver.total_bytes().image_edit == initial.image_edit + edit_bytes);

  // Both previously accepted placements must still be retained for free.
  wire.clear();
  REQUIRE(driver.retain_pinned(first, *pin));
  REQUIRE(driver.retain_pinned(second, *pin));
  driver.flush();
  CHECK(wire.empty());
  CHECK(driver.last_frame_bytes().total() == 0);
}

TEST_CASE("pinned: repeated equal-size edits cost the same across root sizes",
          "[pinned][kitty][edit][bytes]") {
  std::size_t small_edit_bytes = 0;
  for (const auto extent : {Extent{8, 4}, Extent{240, 160}}) {
    CAPTURE(extent.w, extent.h);
    KittyDriver driver;
    std::string wire;
    driver.set_output(&wire);
    const auto pin = driver.pin_image(
        tfsupport::solid(extent.w, extent.h, Pixel{1, 2, 3, 255}));
    REQUIRE(pin);
    driver.flush();
    const auto upload_bytes = wire.size();
    REQUIRE(upload_bytes > 0);
    REQUIRE(driver.last_frame_bytes().image_transmit == upload_bytes);

    std::size_t cumulative_edit_bytes = 0;
    for (const auto red : {std::uint8_t{17}, std::uint8_t{29}}) {
      wire.clear();
      const auto block = tfsupport::solid(3, 2, Pixel{red, 8, 7, 128});
      // The same offset is exactly at the small root's bottom-right edge
      // and in the interior of the much larger root.
      REQUIRE(driver.edit_pinned(*pin, PixelPoint{5, 2}, block,
                                 ImageComposition::Overwrite));
      driver.flush();

      const auto commands = tfsupport::apcs(wire);
      REQUIRE(commands.size() == 1);
      CHECK(tfsupport::key_value(commands[0], "a") == "f");
      CHECK(tfsupport::key_value(commands[0], "i") == std::to_string(pin->id));
      CHECK(tfsupport::key_value(commands[0], "s") == "3");
      CHECK(tfsupport::key_value(commands[0], "v") == "2");
      CHECK(tfsupport::key_value(commands[0], "x") == "5");
      CHECK(tfsupport::key_value(commands[0], "y") == "2");
      const auto raw = std::as_bytes(block.pixels());
      CHECK(tfsupport::reassemble(wire) ==
            std::vector<std::byte>{raw.begin(), raw.end()});
      REQUIRE(wire.size() > std::to_string(pin->id).size());
      // Image IDs are variable-length decimal fields. All other wire bytes
      // for this edit must be independent of the resident root's extent.
      const auto normalized = wire.size() - std::to_string(pin->id).size();
      if (small_edit_bytes == 0) small_edit_bytes = normalized;
      CHECK(normalized == small_edit_bytes);

      cumulative_edit_bytes += wire.size();
      const auto frame = driver.last_frame_bytes();
      CHECK(frame.image_edit == wire.size());
      CHECK(frame.image_transmit == 0);
      CHECK(frame.cells == 0);
      CHECK(driver.total_bytes().image_edit == cumulative_edit_bytes);
      CHECK(driver.total_bytes().image_transmit == upload_bytes);
      CHECK(driver.total_bytes().total() ==
            upload_bytes + cumulative_edit_bytes);
    }
  }
}

TEST_CASE(
    "pinned: synchronized partial edits bill only the APC as image traffic",
    "[pinned][kitty][edit][bytes]") {
  KittyDriver driver;
  std::string wire;
  driver.set_output(&wire);
  const auto root =
      driver.pin_image(tfsupport::solid(4, 3, Pixel{1, 2, 3, 255}));
  REQUIRE(root);
  driver.flush();
  const auto upload_bytes = wire.size();
  REQUIRE(driver.last_frame_bytes().image_transmit == upload_bytes);
  REQUIRE(upload_bytes > 0);

  driver.set_sync_updates(true);
  wire.clear();
  const Image block{1, 1, {Pixel{9, 8, 7, 128}}};
  REQUIRE(driver.edit_pinned(*root, PixelPoint{3, 2}, block,
                             ImageComposition::AlphaBlend));
  driver.flush();

  // No cells were drawn, but synchronized-output delimiters are on the wire
  // and must be billed as overhead, not as part of the image edit.
  const std::string begin = "\033[?2026h";
  const std::string end = "\033[?2026l";
  REQUIRE(wire.starts_with(begin));
  REQUIRE(wire.ends_with(end));
  const auto commands = tfsupport::apcs(wire);
  REQUIRE(commands.size() == 1);
  CHECK(tfsupport::key_value(commands[0], "a") == "f");
  CHECK(tfsupport::key_value(commands[0], "r") == "1");
  CHECK(tfsupport::key_value(commands[0], "i") == std::to_string(root->id));
  CHECK(tfsupport::key_value(commands[0], "x") == "3");
  CHECK(tfsupport::key_value(commands[0], "y") == "2");
  CHECK(tfsupport::reassemble(wire) ==
        std::vector<std::byte>{std::byte{9}, std::byte{8}, std::byte{7},
                               std::byte{128}});
  const auto overhead = begin.size() + end.size();
  REQUIRE(wire.size() > overhead);
  const auto edit_bytes = wire.size() - overhead;
  const auto frame = driver.last_frame_bytes();
  CHECK(frame.cells == overhead);
  CHECK(frame.image_edit == edit_bytes);
  CHECK(frame.image_transmit == 0);
  CHECK(frame.total() == wire.size());

  // Refusal must add no image traffic. The flush itself still emits the
  // synchronized-output delimiters, which belong to the cells bucket.
  wire.clear();
  const auto refused = driver.edit_pinned(*root, PixelPoint{4, 2}, block,
                                          ImageComposition::AlphaBlend);
  REQUIRE_FALSE(refused);
  CHECK(refused.error().severity == Severity::Warning);
  driver.flush();
  CHECK(wire == begin + end);
  const auto refused_frame = driver.last_frame_bytes();
  CHECK(refused_frame.cells == overhead);
  CHECK(refused_frame.image_edit == 0);
  CHECK(refused_frame.image_transmit == 0);
  CHECK(refused_frame.total() == wire.size());
  const auto cumulative = driver.total_bytes();
  CHECK(cumulative.cells == 2 * overhead);
  CHECK(cumulative.image_edit == edit_bytes);
  CHECK(cumulative.image_transmit == upload_bytes);
  CHECK(cumulative.total() == upload_bytes + edit_bytes + 2 * overhead);
}

TEST_CASE("pinned: interleaved edits keep pending byte meters per driver",
          "[pinned][kitty][edit][bytes]") {
  KittyDriver first;
  KittyDriver second;
  std::string first_wire, second_wire;
  first.set_output(&first_wire);
  second.set_output(&second_wire);
  const auto root = tfsupport::solid(4, 3, Pixel{1, 2, 3, 255});
  const auto first_pin = first.pin_image(root);
  const auto second_pin = second.pin_image(root);
  REQUIRE(first_pin);
  REQUIRE(second_pin);
  first.flush();
  second.flush();
  const auto first_upload = first_wire.size();
  const auto second_upload = second_wire.size();
  REQUIRE(first_upload > 0);
  REQUIRE(second_upload > 0);
  first_wire.clear();
  second_wire.clear();

  const Image small{1, 1, {Pixel{9, 8, 7, 128}}};
  const auto wide = tfsupport::solid(3, 2, Pixel{17, 19, 23, 255});
  REQUIRE(first.edit_pinned(*first_pin, PixelPoint{3, 2}, small,
                            ImageComposition::AlphaBlend));
  REQUIRE(second.edit_pinned(*second_pin, PixelPoint{1, 1}, wide,
                             ImageComposition::Overwrite));
  REQUIRE_FALSE(first.edit_pinned(*first_pin, PixelPoint{4, 2}, small,
                                  ImageComposition::AlphaBlend));

  // Flush in reverse submission order. A shared pending byte accumulator
  // would misattribute the first driver's still-unflushed edit to the second.
  second.flush();
  REQUIRE(first_wire.empty());
  REQUIRE_FALSE(second_wire.empty());
  CHECK(second.last_frame_bytes().image_edit == second_wire.size());
  CHECK(second.last_frame_bytes().image_transmit == 0);
  CHECK(second.last_frame_bytes().cells == 0);
  CHECK(first.total_bytes().image_edit == 0);
  first.flush();

  const auto first_commands = tfsupport::apcs(first_wire);
  const auto second_commands = tfsupport::apcs(second_wire);
  REQUIRE(first_commands.size() == 1);
  REQUIRE(second_commands.size() == 1);
  CHECK(tfsupport::key_value(first_commands[0], "a") == "f");
  CHECK(tfsupport::key_value(second_commands[0], "a") == "f");
  CHECK(tfsupport::reassemble(first_wire) ==
        std::vector<std::byte>{std::byte{9}, std::byte{8}, std::byte{7},
                               std::byte{128}});
  const auto wide_raw = std::as_bytes(wide.pixels());
  CHECK(tfsupport::reassemble(second_wire) ==
        std::vector<std::byte>{wide_raw.begin(), wide_raw.end()});
  REQUIRE(first_wire.size() != second_wire.size());
  CHECK(first.last_frame_bytes().image_edit == first_wire.size());
  CHECK(first.last_frame_bytes().image_transmit == 0);
  CHECK(first.last_frame_bytes().cells == 0);
  CHECK(first.total_bytes().image_transmit == first_upload);
  CHECK(second.total_bytes().image_transmit == second_upload);
  CHECK(first.total_bytes().image_edit == first_wire.size());
  CHECK(second.total_bytes().image_edit == second_wire.size());
  CHECK(first.total_bytes().total() == first_upload + first_wire.size());
  CHECK(second.total_bytes().total() == second_upload + second_wire.size());
}
