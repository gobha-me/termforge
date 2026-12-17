#include <catch2/catch_test_macros.hpp>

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
enum class PipeSignal { Default, Blocked, Pending, Handled, Ignored };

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

  const bool blocked =
      signal == PipeSignal::Blocked || signal == PipeSignal::Pending;
  sigset_t mask;
  ::sigemptyset(&mask);
  ::sigaddset(&mask, SIGUSR2);
  if (blocked) ::sigaddset(&mask, SIGPIPE);
  if (::pthread_sigmask(SIG_SETMASK, &mask, nullptr) != 0) return 11;
  if (signal == PipeSignal::Pending &&
      ::pthread_kill(::pthread_self(), SIGPIPE) != 0)
    return 12;
  sigset_t pending;
  const int expected_pending = signal == PipeSignal::Pending ? 1 : 0;
  if (::sigpending(&pending) != 0 ||
      ::sigismember(&pending, SIGPIPE) != expected_pending)
    return 13;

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
    if (terminal.set_io({input[0], -1})) return 20;
    if (path == Path::DisconnectedLeave && ::close(peer) != 0) return 21;
    terminal.leave_screen();
    if (path == Path::Healthy && !received(peer, kLeave)) return 22;
    terminal.leave_raw();
    if (terminal.raw() || !terminal.set_io({input[0], out})) return 23;
  }

  if (::fcntl(input[0], F_GETFL) != original_input_flags ||
      ::fcntl(out, F_GETFL) != original_output_flags)
    return 24;

  struct sigaction after{};
  if (::sigaction(SIGPIPE, nullptr, &after) != 0 ||
      after.sa_handler != action.sa_handler ||
      (after.sa_flags & SA_RESTART) == 0 ||
      ::sigismember(&after.sa_mask, SIGUSR1) != 1 || handler_called != 0)
    return 25;
  if (::pthread_sigmask(SIG_SETMASK, nullptr, &mask) != 0 ||
      ::sigismember(&mask, SIGPIPE) != static_cast<int>(blocked) ||
      ::sigismember(&mask, SIGUSR2) != 1 || ::sigpending(&pending) != 0 ||
      ::sigismember(&pending, SIGPIPE) != expected_pending)
    return 26;
  return 0;
}

void check_child(bool socket, Path path,
                 PipeSignal signal = PipeSignal::Default) {
  const pid_t child = ::fork();
  if (child == 0) ::_exit(exercise(socket, path, signal));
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
    check_child(false, Path::DisconnectedLeave, PipeSignal::Pending);
  }
  SECTION("custom disposition") {
    check_child(false, Path::DisconnectedLeave, PipeSignal::Handled);
  }
  SECTION("ignored disposition") {
    check_child(false, Path::DisconnectedLeave, PipeSignal::Ignored);
  }
}
