// gen_gradient round-trips (#322): 1×1 / 1×N / N×1 / normal assets load via
// ImageLoader with deterministic colours and little-endian headers.

#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "gen_gradient.hpp"
#include "termforge/core/image_loader.hpp"
#include "termforge/core/types.hpp"

using termforge::ImageLoader;
using termforge::Pixel;

namespace {

namespace fs = std::filesystem;

struct TempRgba {
  fs::path directory;
  fs::path path;
  explicit TempRgba(const char* name) {
    std::string pattern =
        (fs::temp_directory_path() / "termforge-gen-gradient-XXXXXX").string();
    const auto* made = ::mkdtemp(pattern.data());
    REQUIRE(made != nullptr);
    directory = made;
    path = directory / name;
  }
  ~TempRgba() {
    std::error_code error;
    fs::remove_all(directory, error);
  }
  TempRgba(const TempRgba&) = delete;
  auto operator=(const TempRgba&) -> TempRgba& = delete;
  auto c_str() const -> std::string { return path.string(); }
};

auto expect_pixel(std::uint32_t x, std::uint32_t y, std::uint32_t w,
                  std::uint32_t h) -> Pixel {
  std::uint8_t raw[4]{};
  gen_gradient::fill_pixel(x, y, w, h, raw);
  return Pixel{raw[0], raw[1], raw[2], raw[3]};
}

auto read_u32_le(const char* p) -> std::uint32_t {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(p[0])) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(p[1])) << 8) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(p[2])) << 16) |
         (static_cast<std::uint32_t>(static_cast<unsigned char>(p[3])) << 24);
}

auto round_trip(const std::string& path, std::uint32_t w, std::uint32_t h)
    -> void {
  REQUIRE(gen_gradient::write_file(path, w, h));

  // Header bytes are little-endian even on hosts where uint32_t store differs.
  {
    std::ifstream ifs{path, std::ios::binary};
    REQUIRE(ifs);
    char hdr[8]{};
    REQUIRE(static_cast<bool>(ifs.read(hdr, 8)));
    REQUIRE(read_u32_le(hdr) == w);
    REQUIRE(read_u32_le(hdr + 4) == h);
  }

  auto r = ImageLoader::load(path);
  REQUIRE(r.has_value());
  REQUIRE(r->width() == static_cast<int>(w));
  REQUIRE(r->height() == static_cast<int>(h));
  for (std::uint32_t y = 0; y < h; ++y) {
    for (std::uint32_t x = 0; x < w; ++x) {
      REQUIRE(r->at(static_cast<int>(x), static_cast<int>(y)) ==
              expect_pixel(x, y, w, h));
    }
  }
}

// Load and assert one pixel against a literal the test states itself. The
// values below are computed by hand from the documented ramp -- r = 255 -
// x*255/x_den, g = x*255/x_den, b = y*255/y_den, a = 255, with x_den = w-1
// (or 1 when w == 1) and likewise for y -- deliberately NOT by calling
// fill_pixel. round_trip() alone cannot catch a wrong ramp, because both its
// sides come from the same function it is meant to check.
auto require_pixel(const std::string& path, int x, int y, Pixel want) -> void {
  auto r = ImageLoader::load(path);
  REQUIRE(r.has_value());
  REQUIRE(r->at(x, y) == want);
}

} // namespace

TEST_CASE("gen_gradient: 1x1 has deterministic colour and loads",
          "[gen_gradient][imageloader]") {
  TempRgba tmp("termforge-gen-gradient-1x1.rgba");
  round_trip(tmp.c_str(), 1, 1);
  // Lone sample is the low end of both ramps: red, no green, no blue.
  require_pixel(tmp.c_str(), 0, 0, Pixel{255, 0, 0, 255});
}

TEST_CASE("gen_gradient: 1xN vertical strip round-trips",
          "[gen_gradient][imageloader]") {
  TempRgba tmp("termforge-gen-gradient-1x8.rgba");
  round_trip(tmp.c_str(), 1, 8);
  // w == 1 collapses the x ramp: red pinned high, green pinned 0 throughout.
  // Blue walks y*255/7: 0 at the top, 109 at y=3, 255 at the bottom.
  require_pixel(tmp.c_str(), 0, 0, Pixel{255, 0, 0, 255});
  require_pixel(tmp.c_str(), 0, 3, Pixel{255, 0, 109, 255});
  require_pixel(tmp.c_str(), 0, 7, Pixel{255, 0, 255, 255});
}

TEST_CASE("gen_gradient: Nx1 horizontal strip round-trips",
          "[gen_gradient][imageloader]") {
  TempRgba tmp("termforge-gen-gradient-8x1.rgba");
  round_trip(tmp.c_str(), 8, 1);
  // h == 1 collapses the y ramp: blue is 0 everywhere. Red/green walk
  // x*255/7 -- 109 at x=3, and a full 0/255 swap at the far edge, which is
  // what pins the divisor to w-1 rather than w.
  require_pixel(tmp.c_str(), 0, 0, Pixel{255, 0, 0, 255});
  require_pixel(tmp.c_str(), 3, 0, Pixel{146, 109, 0, 255});
  require_pixel(tmp.c_str(), 7, 0, Pixel{0, 255, 0, 255});
}

TEST_CASE("gen_gradient: normal-size gradient round-trips",
          "[gen_gradient][imageloader]") {
  TempRgba tmp("termforge-gen-gradient-16x16.rgba");
  round_trip(tmp.c_str(), 16, 16);
  // Four corners pin both ramps; the interior sample has three distinct
  // channels, so an r/g swap cannot hide behind a symmetric value.
  require_pixel(tmp.c_str(), 0, 0, Pixel{255, 0, 0, 255});
  require_pixel(tmp.c_str(), 15, 0, Pixel{0, 255, 0, 255});
  require_pixel(tmp.c_str(), 0, 15, Pixel{255, 0, 255, 255});
  require_pixel(tmp.c_str(), 15, 15, Pixel{0, 255, 255, 255});
  require_pixel(tmp.c_str(), 5, 10, Pixel{170, 85, 170, 255});
}

TEST_CASE("gen_gradient: parse_dimension rejects junk without writing",
          "[gen_gradient][failure]") {
  std::uint32_t v = 99;
  REQUIRE_FALSE(gen_gradient::parse_dimension("", &v));
  REQUIRE_FALSE(gen_gradient::parse_dimension("0", &v));
  REQUIRE_FALSE(gen_gradient::parse_dimension("4097", &v));
  REQUIRE_FALSE(gen_gradient::parse_dimension("12x", &v));
  REQUIRE_FALSE(gen_gradient::parse_dimension("-1", &v));
  REQUIRE(gen_gradient::parse_dimension("64", &v));
  REQUIRE(v == 64);

  TempRgba tmp("termforge-gen-gradient-no-write.rgba");
  // Invalid dims must not leave a successful-looking file behind.
  REQUIRE_FALSE(gen_gradient::write_file(tmp.c_str(), 0, 4));
  REQUIRE_FALSE(fs::exists(tmp.path));
  REQUIRE_FALSE(gen_gradient::write_file(tmp.c_str(), 4, 0));
  REQUIRE_FALSE(fs::exists(tmp.path));
  REQUIRE_FALSE(gen_gradient::write_file(tmp.c_str(), 4097, 4));
  REQUIRE_FALSE(fs::exists(tmp.path));
}

TEST_CASE("gen_gradient: unopenable target reports failure, creates nothing",
          "[gen_gradient][failure]") {
  // A directory that does not exist: the ofstream cannot open, so write_file
  // must report failure rather than return a half-written asset. Valid dims,
  // so this exercises the output-error path and not the dimension guard.
  const TempRgba tmp("absent-dir");
  const auto& missing = tmp.path;
  const auto target = missing / "out.rgba";
  REQUIRE_FALSE(gen_gradient::write_file(target.string(), 4, 4));
  REQUIRE_FALSE(fs::exists(target));
  REQUIRE_FALSE(fs::exists(missing));
}

TEST_CASE("gen_gradient: a failed write removes the partial asset",
          "[gen_gradient][failure]") {
  const TempRgba tmp("partial.rgba");
  const auto path = tmp.c_str();
  const pid_t child = ::fork();
  REQUIRE(child >= 0);
  if (child == 0) {
    // A 4x4 asset needs 72 bytes. Let the header fit, then have the kernel
    // reject further writes. The limit and signal handling are child-local.
    const rlimit limit{8, 8};
    if (std::signal(SIGXFSZ, SIG_IGN) == SIG_ERR ||
        ::setrlimit(RLIMIT_FSIZE, &limit) != 0)
      ::_exit(2);
    ::_exit(gen_gradient::write_file(path, 4, 4) ? 1 : 0);
  }

  int status = 0;
  REQUIRE(::waitpid(child, &status, 0) == child);
  REQUIRE(WIFEXITED(status));
  CHECK(WEXITSTATUS(status) == 0);
  CHECK_FALSE(fs::exists(tmp.path));
  REQUIRE(gen_gradient::write_file(path, 4, 4));
  CHECK(fs::file_size(tmp.path) == 72);
}

TEST_CASE("gen_gradient: inclusive dimension endpoints reset stale errno",
          "[gen_gradient][boundary]") {
  struct Dimension {
    const char* text;
    std::uint32_t value;
  };
  const Dimension dimensions[] = {{"1", 1}, {"4096", 4096}};

  for (const auto& dimension : dimensions) {
    CAPTURE(dimension.text);
    std::uint32_t value = 99;
    errno = ERANGE;
    REQUIRE(gen_gradient::parse_dimension(dimension.text, &value));
    CHECK(value == dimension.value);
  }
}

TEST_CASE("gen_gradient: every refused dimension preserves its output",
          "[gen_gradient][boundary][failure]") {
  const char* const inputs[] = {
      nullptr, "",     "0",
      "4097",  "-1",   "12x",
      "1.0",   "0x10", "99999999999999999999999999999999999999"};

  for (const auto* input : inputs) {
    CAPTURE(input);
    std::uint32_t value = 99;
    REQUIRE_FALSE(gen_gradient::parse_dimension(input, &value));
    CHECK(value == 99);
  }
  REQUIRE_FALSE(gen_gradient::parse_dimension("1", nullptr));
}

TEST_CASE("gen_gradient: negative dimensions cannot wrap to valid endpoints",
          "[gen_gradient][boundary][failure]") {
  constexpr auto largest = std::numeric_limits<unsigned long>::max();
  // Unsigned conversion can turn these magnitudes into 1 and 4096.
  for (const auto magnitude : {largest, largest - 4095UL}) {
    const auto input = "-" + std::to_string(magnitude);
    CAPTURE(input);
    std::uint32_t value = 99;
    CHECK_FALSE(gen_gradient::parse_dimension(input.c_str(), &value));
    CHECK(value == 99);
  }
}

TEST_CASE("gen_gradient: maximum-width and maximum-height strips are complete",
          "[gen_gradient][boundary]") {
  struct Strip {
    std::uint32_t width;
    std::uint32_t height;
    std::string header;
    std::string penultimate;
    std::string last;
  };
  const Strip strips[] = {
      {4096, 1, std::string{"\0\x10\0\0\x01\0\0\0", 8},
       std::string{"\x01\xfe\0\xff", 4}, std::string{"\0\xff\0\xff", 4}},
      {1, 4096, std::string{"\x01\0\0\0\0\x10\0\0", 8},
       std::string{"\xff\0\xfe\xff", 4}, std::string{"\xff\0\xff\xff", 4}}};

  for (const auto& strip : strips) {
    DYNAMIC_SECTION(strip.width << "x" << strip.height) {
      TempRgba tmp("termforge-gen-gradient-max-strip.rgba");
      REQUIRE(gen_gradient::write_file(tmp.c_str(), strip.width, strip.height));
      std::ifstream input{tmp.path, std::ios::binary};
      REQUIRE(input);
      const std::string bytes{std::istreambuf_iterator<char>{input}, {}};
      REQUIRE(bytes.size() == 16392);
      CHECK(bytes.substr(0, 8) == strip.header);
      CHECK(bytes.substr(8, 4) == std::string{"\xff\0\0\xff", 4});
      CHECK(bytes.substr(16384, 4) == strip.penultimate);
      CHECK(bytes.substr(16388, 4) == strip.last);
    }
  }
}

TEST_CASE("gen_gradient: invalid axes cannot truncate an existing asset",
          "[gen_gradient][boundary][failure]") {
  struct InvalidExtent {
    std::uint32_t width;
    std::uint32_t height;
  };
  constexpr auto largest = std::numeric_limits<std::uint32_t>::max();
  const InvalidExtent extents[] = {{0, 1},    {1, 0},       {4097, 1},
                                   {1, 4097}, {largest, 1}, {1, largest}};
  const std::string original{"retained\0asset", 14};

  for (const auto& extent : extents) {
    CAPTURE(extent.width, extent.height);
    TempRgba tmp("termforge-gen-gradient-preserve-existing.rgba");
    {
      std::ofstream output{tmp.path, std::ios::binary};
      REQUIRE(output.write(original.data(),
                           static_cast<std::streamsize>(original.size())));
    }
    REQUIRE_FALSE(
        gen_gradient::write_file(tmp.c_str(), extent.width, extent.height));
    std::ifstream input{tmp.path, std::ios::binary};
    REQUIRE(input);
    const std::string bytes{std::istreambuf_iterator<char>{input}, {}};
    CHECK(bytes == original);
  }
}

TEST_CASE(
    "gen_gradient: non-square ramp round-trips every channel in row order",
    "[gen_gradient][imageloader]") {
  TempRgba tmp("non-square.rgba");
  REQUIRE(gen_gradient::write_file(tmp.c_str(), 4, 3));
  REQUIRE(fs::file_size(tmp.path) == 56);
  const auto loaded = ImageLoader::load(tmp.c_str());
  REQUIRE(loaded.has_value());
  REQUIRE(loaded->width() == 4);
  REQUIRE(loaded->height() == 3);

  // Distinct axis lengths exercise both denominators independently. In
  // particular, the middle blue sample truncates to 127, not 128.
  constexpr Pixel expected[] = {
      {255, 0, 0, 255},    {170, 85, 0, 255},   {85, 170, 0, 255},
      {0, 255, 0, 255},    {255, 0, 127, 255},  {170, 85, 127, 255},
      {85, 170, 127, 255}, {0, 255, 127, 255},  {255, 0, 255, 255},
      {170, 85, 255, 255}, {85, 170, 255, 255}, {0, 255, 255, 255},
  };
  REQUIRE(loaded->pixels().size() == 12);
  for (std::size_t i = 0; i < 12; ++i) {
    CAPTURE(i);
    CHECK(loaded->pixels()[i] == expected[i]);
  }
}

TEST_CASE("gen_gradient: the little-endian writer emits all four octets",
          "[gen_gradient][boundary][failure]") {
  // Dimension headers only exercise the lower two octets (1..4096).
  // A direct check also distinguishes the upper two shifts and masks.
  std::ostringstream output;
  REQUIRE(gen_gradient::write_u32_le(output, 0xfedcba98u));
  REQUIRE(gen_gradient::write_u32_le(output, 0x01020304u));
  const std::string expected{"\x98\xba\xdc\xfe\x04\x03\x02\x01", 8};
  CHECK(output.str() == expected);

  // A failed output stream must report refusal, not claim a header was written.
  output.setstate(std::ios::badbit);
  CHECK_FALSE(gen_gradient::write_u32_le(output, 0x12345678u));
  CHECK(output.str() == expected);
}
