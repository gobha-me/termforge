// The shared capture helper must respect the scratch directory even though
// its files have no directory entry by the time the caller receives them.
#include <catch2/catch_test_macros.hpp>

#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "support/temporary_file.hpp"

namespace {

namespace fs = std::filesystem;

struct ScratchDirectory {
  fs::path path;

  ScratchDirectory() {
    auto pattern = (fs::temp_directory_path() /
                    "termforge capture directory with spaces.XXXXXX")
                       .string();
    const auto* made = ::mkdtemp(pattern.data());
    REQUIRE(made != nullptr);
    path = fs::canonical(made);
  }
  ~ScratchDirectory() {
    std::error_code error;
    fs::remove_all(path, error);
  }
};

struct TempEnvironment {
  std::optional<std::string> saved;

  explicit TempEnvironment(const fs::path& path) {
    if (const auto* value = ::getenv("TMPDIR")) saved = value;
    REQUIRE(::setenv("TMPDIR", path.c_str(), 1) == 0);
  }
  ~TempEnvironment() {
    if (saved)
      ::setenv("TMPDIR", saved->c_str(), 1);
    else
      ::unsetenv("TMPDIR");
  }
};

} // namespace

TEST_CASE("sink fixture: captures are anonymous and use the caller's TMPDIR",
          "[sink][fixture]") {
  ScratchDirectory scratch;
  const TempEnvironment environment{scratch.path};
  using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;
  File first{tfsupport::temporary_file(), &std::fclose};
  REQUIRE(first);
  File second{tfsupport::temporary_file(), &std::fclose};
  REQUIRE(second);

  // Open captures are independent and leave no named scratch files behind.
  REQUIRE(fs::is_empty(scratch.path));
  struct stat a{}, b{};
  REQUIRE(::fstat(::fileno(first.get()), &a) == 0);
  REQUIRE(::fstat(::fileno(second.get()), &b) == 0);
  CHECK(a.st_nlink == 0);
  CHECK(b.st_nlink == 0);
  CHECK((a.st_dev != b.st_dev || a.st_ino != b.st_ino));

#ifdef __linux__
  // Linux exposes the original path even after unlink. Checking it rules
  // out silently falling back to /tmp (which also yields an anonymous FILE).
  for (auto* stream : {first.get(), second.get()}) {
    const auto fd = std::to_string(::fileno(stream));
    const auto target = fs::read_symlink(fs::path{"/proc/self/fd"} / fd);
    CHECK(target.parent_path() == scratch.path);
  }
#endif

  constexpr std::array<char, 4> payload{'A', '\0', 'B', '\n'};
  REQUIRE(std::fwrite(payload.data(), 1, payload.size(), first.get()) ==
          payload.size());
  std::rewind(first.get());
  std::array<char, 4> actual{};
  REQUIRE(std::fread(actual.data(), 1, actual.size(), first.get()) ==
          actual.size());
  CHECK(actual == payload);
  CHECK(std::fgetc(second.get()) == EOF);
  first.reset();
  second.reset();
  CHECK(fs::is_empty(scratch.path));
}
