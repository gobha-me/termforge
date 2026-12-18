// The shared capture helper must respect the scratch directory even though
// its files have no directory entry by the time the caller receives them.
#include <catch2/catch_test_macros.hpp>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "support/temporary_file.hpp"

namespace {

namespace fs = std::filesystem;
using File = std::unique_ptr<std::FILE, int (*)(std::FILE*)>;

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

TEST_CASE(
    "sink fixture: capture creation can recover after descriptor exhaustion",
    "[sink][fixture][failure]") {
  ScratchDirectory scratch;
  const TempEnvironment environment{scratch.path};

  // Force mkstemp to fail even when the suite is run as root. Lower only
  // the soft descriptor limit, in a child, so Catch2 and the other suites
  // never inherit the restriction.
  const pid_t child = ::fork();
  REQUIRE(child >= 0);
  if (child == 0) {
    struct rlimit saved{};
    if (::getrlimit(RLIMIT_NOFILE, &saved) != 0) ::_exit(2);
    const rlimit exhausted{0, saved.rlim_max};
    if (::setrlimit(RLIMIT_NOFILE, &exhausted) != 0) ::_exit(3);
    if (auto* unexpected = tfsupport::temporary_file()) {
      std::fclose(unexpected);
      ::_exit(4);
    }
    if (::setrlimit(RLIMIT_NOFILE, &saved) != 0) ::_exit(5);
    auto* recovered = tfsupport::temporary_file();
    if (recovered == nullptr) ::_exit(6);
    const bool written =
        std::fputc('R', recovered) == 'R' && std::fflush(recovered) == 0;
    const int closed = std::fclose(recovered);
    if (!written) ::_exit(7);
    if (closed != 0) ::_exit(8);
    ::_exit(0);
  }

  int status = 0;
  pid_t finished;
  do {
    finished = ::waitpid(child, &status, 0);
  } while (finished == -1 && errno == EINTR);
  REQUIRE(finished == child);
  REQUIRE(WIFEXITED(status));
  INFO("Child: 2/3/5 = limit setup/restore; 4 = unexpected success; "
       "6/7/8 = recovery open/write/close failure");
  CHECK(WEXITSTATUS(status) == 0);
  CHECK(fs::is_empty(scratch.path));
}

TEST_CASE("sink fixture: closing a capture releases its descriptor",
          "[sink][fixture]") {
  ScratchDirectory scratch;
  const TempEnvironment environment{scratch.path};
  File capture{tfsupport::temporary_file(), &std::fclose};
  REQUIRE(capture);
  const int fd = ::fileno(capture.get());
  REQUIRE(fd >= 0);
  REQUIRE(::fcntl(fd, F_GETFD) != -1);

  // No intervening opens: a successful fcntl here would mean fclose did
  // not release the underlying descriptor, even if the file was unlinked.
  const int closed = std::fclose(capture.release());
  errno = 0;
  const int descriptor_state = ::fcntl(fd, F_GETFD);
  const int descriptor_error = errno;
  CHECK(closed == 0);
  CHECK(descriptor_state == -1);
  CHECK(descriptor_error == EBADF);
  CHECK(fs::is_empty(scratch.path));
}
