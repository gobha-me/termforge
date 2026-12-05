// Independent coverage of the scratch-file fixture restored by #428.
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <system_error>

#include <sys/stat.h>
#include <unistd.h>

#include "support/temporary_file.hpp"

namespace {

namespace fs = std::filesystem;

struct ScratchDirectory {
  fs::path root;

  ScratchDirectory() {
    auto pattern = (fs::canonical(fs::temp_directory_path()) /
                    "termforge-capture-test-XXXXXX")
                       .string();
    const auto* made = ::mkdtemp(pattern.data());
    REQUIRE(made != nullptr);
    root = made;
  }

  ~ScratchDirectory() {
    std::error_code error;
    fs::remove_all(root, error);
  }
};

class TempDirEnv {
 public:
  TempDirEnv() {
    if (const auto* value = std::getenv("TMPDIR")) original_ = value;
  }

  ~TempDirEnv() {
    if (original_)
      ::setenv("TMPDIR", original_->c_str(), 1);
    else
      ::unsetenv("TMPDIR");
  }

  auto set(const fs::path& path) -> void {
    REQUIRE(::setenv("TMPDIR", path.c_str(), 1) == 0);
  }

 private:
  std::optional<std::string> original_;
};

using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

auto capture_file() -> File {
  return File{tfsupport::temporary_file(), &std::fclose};
}

} // namespace

TEST_CASE(
    "capture fixture: TMPDIR files are anonymous and independently writable",
    "[sink][fixture]") {
  const ScratchDirectory scratch;
  TempDirEnv env;
  env.set(scratch.root);

  auto first = capture_file();
  auto second = capture_file();
  REQUIRE(first);
  REQUIRE(second);

  for (auto* stream : {first.get(), second.get()}) {
    const auto fd = ::fileno(stream);
    REQUIRE(fd >= 0);
    struct stat info{};
    REQUIRE(::fstat(fd, &info) == 0);
    CHECK(S_ISREG(info.st_mode));
    CHECK(info.st_nlink == 0);
#if defined(__linux__)
    // The directory is empty even for an already-unlinked file in /tmp.
    // Inspect the actual descriptor's former pathname to distinguish the two.
    const auto link =
        fs::read_symlink(fs::path{"/proc/self/fd"} / std::to_string(fd));
    CHECK(link.parent_path() == scratch.root);
#endif
  }
  CHECK(fs::is_empty(scratch.root));

  constexpr std::array<char, 4> payload{'a', '\0', 'b', '\n'};
  REQUIRE(std::fwrite(payload.data(), 1, payload.size(), first.get()) ==
          payload.size());
  REQUIRE(std::fseek(first.get(), 0, SEEK_SET) == 0);
  std::array<char, payload.size()> received{};
  REQUIRE(std::fread(received.data(), 1, received.size(), first.get()) ==
          received.size());
  CHECK(received == payload);
  CHECK(std::fgetc(first.get()) == EOF);
  CHECK(std::feof(first.get()) != 0);

  // A second capture must start empty, even while the first is still open.
  CHECK(std::fgetc(second.get()) == EOF);
  CHECK(std::feof(second.get()) != 0);
  REQUIRE(std::fseek(second.get(), 0, SEEK_SET) == 0);
  REQUIRE(std::fputc('z', second.get()) == 'z');
  REQUIRE(std::fseek(second.get(), 0, SEEK_SET) == 0);
  CHECK(std::fgetc(second.get()) == 'z');
  CHECK(std::fgetc(second.get()) == EOF);

  REQUIRE(std::fseek(first.get(), 0, SEEK_SET) == 0);
  REQUIRE(std::fread(received.data(), 1, received.size(), first.get()) ==
          received.size());
  CHECK(received == payload);

  first.reset();
  second.reset();
  CHECK(fs::is_empty(scratch.root));
}

TEST_CASE("capture fixture: a missing TMPDIR cannot fall back silently",
          "[sink][fixture][failure]") {
  const ScratchDirectory scratch;
  const auto missing = scratch.root / "missing";
  TempDirEnv env;
  env.set(missing);

  // Both a filesystem error resolving TMPDIR and a null stream are refusal.
  // A usable stream would mean the helper wrote outside the caller's root.
  try {
    const auto file = capture_file();
    CHECK_FALSE(file);
  } catch (const fs::filesystem_error&) {
    SUCCEED("Unavailable scratch directory was refused");
  }
  CHECK_FALSE(fs::exists(missing));
  CHECK(fs::is_empty(scratch.root));
}
