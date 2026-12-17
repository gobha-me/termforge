#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <string_view>
#include <thread>

#include <fcntl.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include "termforge/core/terminal.hpp"

// These GNU extensions are not implied by a Linux kernel (e.g. musl).
#if defined(__linux__) && defined(__GLIBC__) && defined(_GNU_SOURCE)
#if __GLIBC_PREREQ(2, 11)
#define TERMFORGE_HAS_PTHREAD_SIGQUEUE
#endif
#if __GLIBC_PREREQ(2, 18)
#define TERMFORGE_HAS_PTHREAD_DEFAULTS
#endif
#endif

namespace {

using namespace std::chrono_literals;
using termforge::Terminal;

constexpr std::string_view kEnter =
    "\033[?1049h\033[?25l\033[2J\033[H\033[?1006h\033[?1002h\033[?2004h";
constexpr std::string_view kLeave =
    "\033[<u\033[?1003l\033[?1002l\033[?1000l\033[?1006l"
    "\033[?2004l\033[0m\033[?25h\033[?1049l";

// Called after synchronous writes, with a nonblocking peer. Check every byte
// and the absence of trailing output, allowing the stream to split reads.
auto received(int peer, std::string_view expected) -> bool {
  char buf[128];
  while (true) {
    const ssize_t n = ::read(peer, buf, sizeof(buf));
    if (n < 0 && errno == EINTR) continue;
    if (n < 0)
      return expected.empty() && (errno == EAGAIN || errno == EWOULDBLOCK);
    if (n == 0 || !expected.starts_with({buf, static_cast<std::size_t>(n)}))
      return false;
    expected.remove_prefix(static_cast<std::size_t>(n));
  }
}

enum class Path { Healthy, DisconnectedEntry, DisconnectedLeave };
enum class PipeSignal {
  Default,
  Blocked,
  ThreadPending,
  ProcessPending,
  BothPending,
  QueuedProcessPending,
  Handled,
  Ignored
};

#if defined(__linux__)
#ifdef TERMFORGE_HAS_PTHREAD_SIGQUEUE
constexpr bool kCanTagThread = true;
#else
constexpr bool kCanTagThread = false;
#endif
constexpr int kThreadToken = 101;
constexpr int kProcessToken = 102;

// Linux keeps separate thread and process queues, even for standard signals.
// Count dequeues, since sigpending() merges both queues into a single bit.
auto check_pending_count(PipeSignal signal, int expected_count) -> int {
  sigset_t set;
  ::sigemptyset(&set);
  ::sigaddset(&set, SIGPIPE);
  const timespec no_wait{};
  int count = 0;
  bool saw_thread_token = false;
  bool saw_process_token = false;
  for (; count < 3; ++count) {
    siginfo_t info{};
    const int received_signal = ::sigtimedwait(&set, &info, &no_wait);
    if (received_signal < 0 && errno == EAGAIN) break;
    if (received_signal != SIGPIPE) return 34;
    if (info.si_code == SI_QUEUE) {
      saw_thread_token |= info.si_value.sival_int == kThreadToken;
      saw_process_token |= info.si_value.sival_int == kProcessToken;
    }
  }
  if (count != expected_count) return 30 + count;
  const bool tagged_thread = kCanTagThread && signal == PipeSignal::BothPending;
  if (saw_thread_token != tagged_thread ||
      saw_process_token != (signal == PipeSignal::QueuedProcessPending))
    return 35;
  return 0;
}
#endif

volatile std::sig_atomic_t handler_called = 0;
void sigpipe_handler(int) {
  handler_called = 1;
}

// Create the endpoints after fork so the parent cannot keep the peer alive.
// Distinct exit codes report fixture failures separately from signal death.
auto exercise(bool socket, Path path, PipeSignal signal) -> int {
  struct sigaction action{};
  action.sa_handler = SIG_DFL;
  if (signal == PipeSignal::Handled) action.sa_handler = sigpipe_handler;
  if (signal == PipeSignal::Ignored) action.sa_handler = SIG_IGN;
  ::sigemptyset(&action.sa_mask);
  ::sigaddset(&action.sa_mask, SIGUSR1);
  action.sa_flags = SA_RESTART;
  if (::sigaction(SIGPIPE, &action, nullptr) != 0) return 10;

  const bool thread_pending =
      signal == PipeSignal::ThreadPending || signal == PipeSignal::BothPending;
  const bool process_pending =
      signal == PipeSignal::ProcessPending || signal == PipeSignal::BothPending;
  const bool queued_process = signal == PipeSignal::QueuedProcessPending;
  const bool blocked = signal == PipeSignal::Blocked || thread_pending ||
                       process_pending || queued_process;
  sigset_t mask;
  ::sigemptyset(&mask);
  ::sigaddset(&mask, SIGUSR2);
  if (blocked) ::sigaddset(&mask, SIGPIPE);
  if (::pthread_sigmask(SIG_SETMASK, &mask, nullptr) != 0) return 11;
  if (signal == PipeSignal::ThreadPending &&
      ::pthread_kill(::pthread_self(), SIGPIPE) != 0)
    return 12;
#if defined(__linux__)
  if (process_pending && ::kill(::getpid(), SIGPIPE) != 0) return 12;
  if (signal == PipeSignal::BothPending) {
#ifdef TERMFORGE_HAS_PTHREAD_SIGQUEUE
    if (::pthread_sigqueue(::pthread_self(), SIGPIPE,
                           sigval{.sival_int = kThreadToken}) != 0)
      return 12;
#else
    if (::pthread_kill(::pthread_self(), SIGPIPE) != 0) return 12;
#endif
  }
  if (queued_process &&
      ::sigqueue(::getpid(), SIGPIPE, sigval{.sival_int = kProcessToken}) != 0)
    return 12;
#endif
  sigset_t pending;
  const int expected_count =
      static_cast<int>(thread_pending) +
      static_cast<int>(process_pending || queued_process);
  const int expected_pending = expected_count > 0 ? 1 : 0;
  if (::sigpending(&pending) != 0 ||
      ::sigismember(&pending, SIGPIPE) != expected_pending)
    return 13;

  const auto signal_state = [&]() -> int {
    struct sigaction after{};
    if (::sigaction(SIGPIPE, nullptr, &after) != 0 ||
        after.sa_handler != action.sa_handler ||
        (after.sa_flags & SA_RESTART) == 0 ||
        ::sigismember(&after.sa_mask, SIGUSR1) != 1 || handler_called != 0)
      return 25;
    sigset_t after_mask;
    if (::pthread_sigmask(SIG_SETMASK, nullptr, &after_mask) != 0 ||
        ::sigismember(&after_mask, SIGPIPE) != static_cast<int>(blocked) ||
        ::sigismember(&after_mask, SIGUSR1) != 0 ||
        ::sigismember(&after_mask, SIGUSR2) != 1 ||
        ::sigpending(&pending) != 0 ||
        ::sigismember(&pending, SIGPIPE) != expected_pending)
      return 26;
    return 0;
  };

  int input[2];
  int output[2];
  if (::pipe(input) != 0) return 14;
  const int opened =
      socket ? ::socketpair(AF_UNIX, SOCK_STREAM, 0, output) : ::pipe(output);
  if (opened != 0) return 15;
  const int peer = output[0];
  const int out = output[1];
  const int original_input_flags = ::fcntl(input[0], F_GETFL);
  const int original_output_flags = ::fcntl(out, F_GETFL);
  if (original_input_flags < 0 || original_output_flags < 0 ||
      ::fcntl(peer, F_SETFL, O_NONBLOCK) != 0)
    return 16;

  {
    Terminal terminal;
    if (!terminal.set_io({input[0], out}) || !terminal.enter_raw()) return 17;
    if (path == Path::DisconnectedEntry && ::close(peer) != 0) return 18;
    terminal.enter_screen();
    if (path != Path::DisconnectedEntry && !received(peer, kEnter)) return 19;
    if (const int error = signal_state(); error != 0) return error;
    if (terminal.set_io({input[0], -1})) return 20;
    if (path == Path::DisconnectedLeave && ::close(peer) != 0) return 21;
    terminal.leave_screen();
    if (path == Path::Healthy && !received(peer, kLeave)) return 22;
    if (const int error = signal_state(); error != 0) return error;
    terminal.leave_raw();
    if (terminal.raw() || !terminal.set_io({input[0], out})) return 23;
  }

  if (::fcntl(input[0], F_GETFL) != original_input_flags ||
      ::fcntl(out, F_GETFL) != original_output_flags)
    return 24;

  if (const int error = signal_state(); error != 0) return error;
#if defined(__linux__)
  if (blocked) return check_pending_count(signal, expected_count);
#endif
  return 0;
}

void check_child(bool socket, Path path,
                 PipeSignal signal = PipeSignal::Default,
                 void (*configure_host)() = nullptr) {
  const pid_t child = ::fork();
  if (child == 0) {
    if (configure_host != nullptr) configure_host();
    ::_exit(exercise(socket, path, signal));
  }
  REQUIRE(child > 0);

  const auto deadline = std::chrono::steady_clock::now() + 2s;
  int status = 0;
  pid_t waited = 0;
  do {
    waited = ::waitpid(child, &status, WNOHANG);
    if (waited == child || (waited < 0 && errno != EINTR)) break;
    waited = 0;
    std::this_thread::sleep_for(1ms);
  } while (std::chrono::steady_clock::now() < deadline);

  const bool timed_out = waited == 0;
  if (timed_out) {
    (void)::kill(child, SIGKILL);
    do {
      waited = ::waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
  }
  REQUIRE_FALSE(timed_out);
  REQUIRE(waited == child);
  const int terminating_signal = WIFSIGNALED(status) ? WTERMSIG(status) : 0;
  const int child_exit = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
  CAPTURE(terminating_signal, SIGPIPE, child_exit);
  if (child_exit >= 30 && child_exit <= 33) {
    FAIL("Child dequeued " << child_exit - 30 << " SIGPIPE signals");
  }
  REQUIRE(terminating_signal == 0);
  REQUIRE(child_exit == 0);
}

} // namespace

TEST_CASE("Terminal handles a disconnected pipe with default SIGPIPE",
          "[terminal-writes][regression]") {
  SECTION("entry") {
    check_child(false, Path::DisconnectedEntry);
  }
  SECTION("leave after successful entry") {
    check_child(false, Path::DisconnectedLeave);
  }
}

TEST_CASE("Terminal handles a disconnected socket with default SIGPIPE",
          "[terminal-writes][regression]") {
  SECTION("entry") {
    check_child(true, Path::DisconnectedEntry);
  }
  SECTION("leave after successful entry") {
    check_child(true, Path::DisconnectedLeave);
  }
}

TEST_CASE("Terminal writes complete screen controls over connected streams",
          "[terminal-writes]") {
  SECTION("pipe") {
    check_child(false, Path::Healthy);
  }
  SECTION("socket") {
    check_child(true, Path::Healthy);
  }
}

TEST_CASE("Terminal preserves the host SIGPIPE state on a disconnected pipe",
          "[terminal-writes][regression]") {
  SECTION("blocked without a pending signal") {
    check_child(false, Path::DisconnectedLeave, PipeSignal::Blocked);
  }
  SECTION("blocked with a pending signal") {
    check_child(false, Path::DisconnectedLeave, PipeSignal::ThreadPending);
  }
  SECTION("custom disposition") {
    check_child(false, Path::DisconnectedLeave, PipeSignal::Handled);
  }
  SECTION("ignored disposition") {
    check_child(false, Path::DisconnectedLeave, PipeSignal::Ignored);
  }
}

#if defined(__linux__)
TEST_CASE("Terminal preserves the separate Linux SIGPIPE queues",
          "[terminal-writes][regression][sigpipe-queues]") {
  const bool socket = GENERATE(false, true);
  const Path path = GENERATE(Path::Healthy, Path::DisconnectedLeave);
  CAPTURE(socket, path == Path::DisconnectedLeave);

  SECTION("process-directed SIGPIPE") {
    check_child(socket, path, PipeSignal::ProcessPending);
  }
  SECTION("thread-directed SIGPIPE") {
    check_child(socket, path, PipeSignal::ThreadPending);
  }
  SECTION("both process-directed and thread-directed SIGPIPE") {
    check_child(socket, path, PipeSignal::BothPending);
  }
  SECTION("process-directed SIGPIPE with a queued value") {
    check_child(socket, path, PipeSignal::QueuedProcessPending);
  }
}
#endif

#ifdef TERMFORGE_HAS_PTHREAD_DEFAULTS
TEST_CASE("Terminal control writes are independent of host pthread defaults",
          "[terminal-writes][regression][pthread-defaults]") {
  const bool socket = GENERATE(false, true);
  const Path path =
      GENERATE(Path::Healthy, Path::DisconnectedEntry, Path::DisconnectedLeave);
  CAPTURE(socket, path == Path::Healthy, path == Path::DisconnectedEntry);

  SECTION("detached threads") {
    check_child(socket, path, PipeSignal::Default, [] {
      // Make a null-attribute launch fail before it can run a detached
      // writer against borrowed storage. Missing entry bytes then expose
      // the dependency without racing the writer or joining a detached id.
      cpu_set_t none;
      CPU_ZERO(&none);
      pthread_attr_t attr;
      if (::pthread_attr_init(&attr) != 0 ||
          ::pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) != 0 ||
          ::pthread_attr_setaffinity_np(&attr, sizeof(none), &none) != 0 ||
          ::pthread_setattr_default_np(&attr) != 0 ||
          ::pthread_attr_destroy(&attr) != 0)
        ::_exit(36);
    });
  }

#ifdef PTHREAD_ATTR_NO_SIGMASK_NP
  SECTION("explicitly unblocked SIGPIPE") {
    const auto signal = GENERATE(PipeSignal::Default, PipeSignal::BothPending);
    CAPTURE(signal == PipeSignal::BothPending);
    check_child(socket, path, signal, [] {
      sigset_t empty;
      ::sigemptyset(&empty);
      pthread_attr_t attr;
      if (::pthread_attr_init(&attr) != 0 ||
          ::pthread_attr_setsigmask_np(&attr, &empty) != 0 ||
          ::pthread_setattr_default_np(&attr) != 0 ||
          ::pthread_attr_destroy(&attr) != 0)
        ::_exit(37);
    });
  }
#endif
}
#endif
