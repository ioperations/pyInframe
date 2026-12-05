#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "core/ipc.h"
#include "test_suites.h"
#include "test_util.h"

namespace pyinframe_tests {

using namespace pyinframe;
using pyintest::contains;
using pyintest::TempDir;

namespace {

ProcessOptions sh(const std::string& script, int timeout_ms = 5000) {
  ProcessOptions options;
  options.program = "/bin/sh";
  options.args = {"-c", script};
  options.timeout_ms = timeout_ms;
  return options;
}

// One-shot loopback TCP server: accepts a single connection, drains it until
// the peer half-closes, replies once, and hangs up.
class TcpEchoServer {
 public:
  explicit TcpEchoServer(std::string reply, std::chrono::milliseconds delay =
                                                std::chrono::milliseconds(0))
      : reply_(std::move(reply)), delay_(delay) {
    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd_ >= 0);
    struct sockaddr_in address;
    std::memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    CHECK(::bind(fd_, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) == 0);
    socklen_t length = sizeof(address);
    CHECK(::getsockname(fd_, reinterpret_cast<struct sockaddr*>(&address), &length) == 0);
    port_ = ntohs(address.sin_port);
    CHECK(::listen(fd_, 1) == 0);
    thread_ = std::thread([this] { serve(); });
  }

  ~TcpEchoServer() {
    if (thread_.joinable()) {
      thread_.join();
    }
    ::close(fd_);
  }

  TcpEchoServer(const TcpEchoServer&) = delete;
  TcpEchoServer& operator=(const TcpEchoServer&) = delete;

  int port() const { return port_; }

 private:
  void serve() {
    const int client = ::accept(fd_, nullptr, nullptr);
    if (client < 0) {
      return;
    }
    char buffer[256];
    while (true) {
      const ssize_t count = ::recv(client, buffer, sizeof(buffer), 0);
      if (count <= 0) {
        break;
      }
    }
    std::this_thread::sleep_for(delay_);
    if (!reply_.empty()) {
      ::send(client, reply_.data(), reply_.size(), 0);
    }
    ::close(client);
  }

  int fd_ = -1;
  int port_ = 0;
  std::string reply_;
  std::chrono::milliseconds delay_;
  std::thread thread_;
};

// Same idea over AF_UNIX; the path lives in a short-lived temp directory.
class UdsEchoServer {
 public:
  explicit UdsEchoServer(std::string path, std::string reply)
      : path_(std::move(path)), reply_(std::move(reply)) {
    ::unlink(path_.c_str());
    fd_ = ::socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(fd_ >= 0);
    struct sockaddr_un address;
    std::memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    std::strncpy(address.sun_path, path_.c_str(), sizeof(address.sun_path) - 1);
    CHECK(::bind(fd_, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) == 0);
    CHECK(::listen(fd_, 1) == 0);
    thread_ = std::thread([this] { serve(); });
  }

  ~UdsEchoServer() {
    if (thread_.joinable()) {
      thread_.join();
    }
    ::close(fd_);
    ::unlink(path_.c_str());
  }

  UdsEchoServer(const UdsEchoServer&) = delete;
  UdsEchoServer& operator=(const UdsEchoServer&) = delete;

 private:
  void serve() {
    const int client = ::accept(fd_, nullptr, nullptr);
    if (client < 0) {
      return;
    }
    char buffer[256];
    while (true) {
      const ssize_t count = ::recv(client, buffer, sizeof(buffer), 0);
      if (count <= 0) {
        break;
      }
    }
    ::send(client, reply_.data(), reply_.size(), 0);
    ::close(client);
  }

  std::string path_;
  std::string reply_;
  int fd_ = -1;
  std::thread thread_;
};

// Returns an ephemeral loopback port that is definitely not listening.
int dead_port() {
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  struct sockaddr_in address;
  std::memset(&address, 0, sizeof(address));
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  address.sin_port = 0;
  ::bind(fd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address));
  socklen_t length = sizeof(address);
  ::getsockname(fd, reinterpret_cast<struct sockaddr*>(&address), &length);
  const int port = ntohs(address.sin_port);
  ::close(fd);
  return port;
}

}  // namespace

void test_ipc_process() {
  {
    ProcessOptions options;
    const IoResult missing = run_process(options);
    CHECK(!missing.ok);
    CHECK(contains(missing.error, "missing a program"));
  }

  {
    ProcessOptions options;
    options.program = "/bin/echo";
    options.args = {"hello"};
    const IoResult io = run_process(options);
    CHECK(io.ok);
    CHECK(io.exit_code == 0);
    CHECK(io.stdout_data == "hello\n");
    CHECK(io.stderr_data.empty());
    CHECK(!io.timed_out);
  }

  {
    // One argv element with a space survives as one argv entry.
    ProcessOptions options;
    options.program = "/bin/echo";
    options.args = {"a b", "c"};
    const IoResult io = run_process(options);
    CHECK(io.ok);
    CHECK(io.stdout_data == "a b c\n");
  }

  {
    ProcessOptions options;
    options.program = "/bin/cat";
    options.stdin_data = "feed-me";
    const IoResult io = run_process(options);
    CHECK(io.ok);
    CHECK(io.stdout_data == "feed-me");
  }

  {
    const IoResult io = run_process(sh("echo oops 1>&2"));
    CHECK(io.ok);
    CHECK(io.stdout_data.empty());
    CHECK(io.stderr_data == "oops\n");
  }

  {
    const IoResult io = run_process(sh("exit 3"));
    CHECK(!io.ok);
    CHECK(io.exit_code == 3);
    CHECK(contains(io.error, "process exited with code 3"));
  }

  {
    ProcessOptions options;
    options.program = "/definitely/not/a/binary";
    const IoResult io = run_process(options);
    CHECK(!io.ok);
    CHECK(io.exit_code == 127);  // child _exit(127) after execvp failure
  }

  {
    ProcessOptions options;
    options.program = "/bin/sleep";
    options.args = {"30"};
    options.timeout_ms = 100;
    const IoResult io = run_process(options);
    CHECK(!io.ok);
    CHECK(io.timed_out);
    CHECK(contains(io.error, "process timed out"));
  }

  {
    // Output larger than max_output is truncated with an error.
    ProcessOptions options;
    options.program = "/bin/dd";
    options.args = {"if=/dev/zero", "bs=1024", "count=64"};
    options.max_output = 2048;
    const IoResult io = run_process(options);
    CHECK(!io.ok);
    CHECK(contains(io.error, "max_output"));
    CHECK(io.stdout_data.size() == 2048);
  }
}

void test_ipc_socket() {
  {
    SocketOptions options;
    options.transport = "sctp";
    const IoResult io = run_socket(options);
    CHECK(!io.ok);
    CHECK(contains(io.error, "unsupported transport"));
  }

  {
    SocketOptions options;
    options.transport = "uds";
    const IoResult io = run_socket(options);
    CHECK(!io.ok);
    CHECK(contains(io.error, "uds transport requires a socket path"));
  }

  {
    // Nothing is listening: connect fails fast with the aggregate error.
    SocketOptions options;
    options.transport = "tcp";
    options.host = "127.0.0.1";
    options.port = dead_port();
    options.timeout_ms = 2000;
    const IoResult io = run_socket(options);
    CHECK(!io.ok);
    CHECK(contains(io.error, "tcp connect failed"));
  }

  {
    SocketOptions options;
    options.transport = "uds";
    options.path = "/tmp/pyinframe_no_such_socket_file";
    options.timeout_ms = 2000;
    const IoResult io = run_socket(options);
    CHECK(!io.ok);
    CHECK(contains(io.error, "connect failed"));
  }

  {
    TcpEchoServer server("PONG");
    SocketOptions options;
    options.transport = "tcp";
    options.host = "127.0.0.1";
    options.port = server.port();
    options.send_data = "PING";
    options.timeout_ms = 3000;
    const IoResult io = run_socket(options);
    CHECK(io.ok);
    CHECK(!io.timed_out);
    CHECK(io.stdout_data == "PONG");
  }

  {
    // No send_data: connect and read only.
    TcpEchoServer server("HELLO-ONLY");
    SocketOptions options;
    options.transport = "tcp";
    options.host = "127.0.0.1";
    options.port = server.port();
    options.timeout_ms = 3000;
    const IoResult io = run_socket(options);
    CHECK(io.ok);
    CHECK(io.stdout_data == "HELLO-ONLY");
  }

  {
    TempDir temp("uds");
    const std::string path = (temp.path() / "echo.sock").string();
    CHECK(path.size() < 100);  // sun_path budget
    UdsEchoServer server(path, "UDSPONG");
    SocketOptions options;
    options.transport = "uds";
    options.path = path;
    options.send_data = "UDS-PING";
    options.timeout_ms = 3000;
    const IoResult io = run_socket(options);
    CHECK(io.ok);
    CHECK(io.stdout_data == "UDSPONG");
  }

  {
    // Server accepts but stays silent past the deadline.
    TcpEchoServer server("", std::chrono::milliseconds(800));
    SocketOptions options;
    options.transport = "tcp";
    options.host = "127.0.0.1";
    options.port = server.port();
    options.send_data = "PING";
    options.timeout_ms = 150;
    const IoResult io = run_socket(options);
    CHECK(!io.ok);
    CHECK(io.timed_out);
    CHECK(contains(io.error, "socket timed out"));
  }
}

}  // namespace pyinframe_tests
