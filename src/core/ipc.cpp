#include "core/ipc.h"

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <vector>

namespace pyinframe {
namespace {

using Clock = std::chrono::steady_clock;

int remaining_ms(Clock::time_point deadline) {
  const auto now = Clock::now();
  if (now >= deadline) {
    return 0;
  }
  return static_cast<int>(
      std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
}

bool set_nonblocking(int fd) {
  const int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

int wait_for(int fd, short events, int timeout_ms) {
  struct pollfd descriptor;
  descriptor.fd = fd;
  descriptor.events = events;
  descriptor.revents = 0;
  const int result = poll(&descriptor, 1, timeout_ms);
  if (result <= 0) {
    return result;
  }
  return descriptor.revents;
}

bool write_all(int fd, const std::string& data, Clock::time_point deadline,
               std::string* error) {
  std::size_t offset = 0;
  while (offset < data.size()) {
    const int poll_result = wait_for(fd, POLLOUT, remaining_ms(deadline));
    if (poll_result == 0) {
      *error = "timeout while writing to process";
      return false;
    }
    if (poll_result < 0) {
      *error = std::string("poll failed: ") + std::strerror(errno);
      return false;
    }
    const ssize_t written = write(fd, data.data() + offset, data.size() - offset);
    if (written < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        continue;
      }
      *error = std::string("write failed: ") + std::strerror(errno);
      return false;
    }
    offset += static_cast<std::size_t>(written);
  }
  return true;
}

void read_available(int fd, std::string* output, std::size_t max_output, bool* eof,
                    bool* overflow) {
  char buffer[16 * 1024];
  while (!*eof) {
    const ssize_t count = read(fd, buffer, sizeof(buffer));
    if (count > 0) {
      if (output->size() + static_cast<std::size_t>(count) > max_output) {
        const std::size_t allowed = max_output - output->size();
        output->append(buffer, allowed);
        *overflow = true;
        return;
      }
      output->append(buffer, static_cast<std::size_t>(count));
    } else if (count == 0) {
      *eof = true;
    } else {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
        return;
      }
      *eof = true;
    }
  }
}

}  // namespace

IoResult run_process(const ProcessOptions& options) {
  IoResult result;
  if (options.program.empty()) {
    result.ok = false;
    result.error = "process task is missing a program";
    return result;
  }

  int input_pipe[2] = {-1, -1};
  int output_pipe[2] = {-1, -1};
  int error_pipe[2] = {-1, -1};
  if (pipe(input_pipe) != 0 || pipe(output_pipe) != 0 || pipe(error_pipe) != 0) {
    result.ok = false;
    result.error = std::string("pipe failed: ") + std::strerror(errno);
    return result;
  }

  const pid_t pid = fork();
  if (pid < 0) {
    result.ok = false;
    result.error = std::string("fork failed: ") + std::strerror(errno);
    return result;
  }

  if (pid == 0) {
    dup2(input_pipe[0], STDIN_FILENO);
    dup2(output_pipe[1], STDOUT_FILENO);
    dup2(error_pipe[1], STDERR_FILENO);
    close(input_pipe[0]);
    close(input_pipe[1]);
    close(output_pipe[0]);
    close(output_pipe[1]);
    close(error_pipe[0]);
    close(error_pipe[1]);

    std::vector<char*> argv;
    argv.reserve(options.args.size() + 2);
    argv.push_back(const_cast<char*>(options.program.c_str()));
    for (const std::string& arg : options.args) {
      argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    execvp(options.program.c_str(), argv.data());
    _exit(127);
  }

  close(input_pipe[0]);
  close(output_pipe[1]);
  close(error_pipe[1]);

  set_nonblocking(output_pipe[0]);
  set_nonblocking(error_pipe[0]);
  set_nonblocking(input_pipe[1]);

  const auto deadline =
      Clock::now() + std::chrono::milliseconds(options.timeout_ms > 0 ? options.timeout_ms : 1);

  std::string write_error;
  if (!options.stdin_data.empty() &&
      !write_all(input_pipe[1], options.stdin_data, deadline, &write_error)) {
    result.ok = false;
    result.timed_out = write_error.find("timeout") != std::string::npos;
    result.error = write_error;
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    close(input_pipe[1]);
    close(output_pipe[0]);
    close(error_pipe[0]);
    return result;
  }
  close(input_pipe[1]);

  bool stdout_eof = false;
  bool stderr_eof = false;
  bool overflow = false;
  while (!stdout_eof || !stderr_eof) {
    const int timeout = remaining_ms(deadline);
    if (timeout <= 0) {
      result.timed_out = true;
      break;
    }

    struct pollfd descriptors[2];
    int count = 0;
    int stdout_index = -1;
    int stderr_index = -1;
    if (!stdout_eof) {
      stdout_index = count;
      descriptors[count++] = {output_pipe[0], POLLIN, 0};
    }
    if (!stderr_eof) {
      stderr_index = count;
      descriptors[count++] = {error_pipe[0], POLLIN, 0};
    }

    const int poll_result = poll(descriptors, static_cast<nfds_t>(count), timeout);
    if (poll_result == 0) {
      result.timed_out = true;
      break;
    }
    if (poll_result < 0) {
      if (errno == EINTR) {
        continue;
      }
      result.ok = false;
      result.error = std::string("poll failed: ") + std::strerror(errno);
      break;
    }

    if (stdout_index >= 0 &&
        (descriptors[stdout_index].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      read_available(output_pipe[0], &result.stdout_data, options.max_output, &stdout_eof,
                     &overflow);
    }
    if (stderr_index >= 0 &&
        (descriptors[stderr_index].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
      read_available(error_pipe[0], &result.stderr_data, options.max_output, &stderr_eof,
                     &overflow);
    }
    if (overflow) {
      result.ok = false;
      result.error = "process output exceeded max_output";
      break;
    }
  }

  close(output_pipe[0]);
  close(error_pipe[0]);

  if (result.timed_out) {
    kill(pid, SIGKILL);
  }

  int status = 0;
  while (true) {
    const pid_t waited = waitpid(pid, &status, WNOHANG);
    if (waited == pid) {
      break;
    }
    if (waited < 0 && errno != EINTR) {
      break;
    }
    if (remaining_ms(deadline) <= 0) {
      result.timed_out = true;
      result.ok = false;
      result.error = "process timed out";
      kill(pid, SIGKILL);
      while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
      }
      break;
    }
    usleep(1000);
  }

  if (WIFEXITED(status)) {
    result.exit_code = WEXITSTATUS(status);
  } else if (WIFSIGNALED(status)) {
    result.exit_code = 128 + WTERMSIG(status);
  }

  if (result.timed_out) {
    result.ok = false;
    result.error = "process timed out";
  } else if (!result.ok) {
    // keep existing error
  } else if (result.exit_code != 0) {
    result.ok = false;
    result.error = "process exited with code " + std::to_string(result.exit_code);
  }

  return result;
}

IoResult run_socket(const SocketOptions& options) {
  IoResult result;
  const auto deadline =
      Clock::now() + std::chrono::milliseconds(options.timeout_ms > 0 ? options.timeout_ms : 1);

  int fd = -1;
  if (options.transport == "uds") {
    if (options.path.empty()) {
      result.ok = false;
      result.error = "uds transport requires a socket path";
      return result;
    }
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
      result.ok = false;
      result.error = std::string("socket failed: ") + std::strerror(errno);
      return result;
    }
    struct sockaddr_un address;
    std::memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    if (options.path.size() >= sizeof(address.sun_path)) {
      close(fd);
      result.ok = false;
      result.error = "socket path is too long";
      return result;
    }
    std::strncpy(address.sun_path, options.path.c_str(), sizeof(address.sun_path) - 1);
    set_nonblocking(fd);
    if (connect(fd, reinterpret_cast<struct sockaddr*>(&address), sizeof(address)) != 0) {
      if (errno != EINPROGRESS) {
        result.ok = false;
        result.error = std::string("connect failed: ") + std::strerror(errno);
        close(fd);
        return result;
      }
      const int ready = wait_for(fd, POLLOUT, remaining_ms(deadline));
      int socket_error = 0;
      socklen_t length = sizeof(socket_error);
      if (ready <= 0 ||
          getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &length) != 0 ||
          socket_error != 0) {
        result.ok = false;
        result.timed_out = ready == 0;
        result.error = result.timed_out ? "connect timed out"
                                        : std::string("connect failed: ") + std::strerror(socket_error);
        close(fd);
        return result;
      }
    }
  } else if (options.transport == "tcp") {
    struct addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* resolved = nullptr;
    const std::string port = std::to_string(options.port);
    const int lookup = getaddrinfo(options.host.c_str(), port.c_str(), &hints, &resolved);
    if (lookup != 0) {
      result.ok = false;
      result.error = std::string("getaddrinfo failed: ") + gai_strerror(lookup);
      return result;
    }

    for (struct addrinfo* entry = resolved; entry != nullptr; entry = entry->ai_next) {
      const int candidate = socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
      if (candidate < 0) {
        continue;
      }
      set_nonblocking(candidate);
      if (connect(candidate, entry->ai_addr, entry->ai_addrlen) == 0) {
        fd = candidate;
      } else if (errno == EINPROGRESS) {
        const int ready = wait_for(candidate, POLLOUT, remaining_ms(deadline));
        int socket_error = 0;
        socklen_t length = sizeof(socket_error);
        if (ready > 0 &&
            getsockopt(candidate, SOL_SOCKET, SO_ERROR, &socket_error, &length) == 0 &&
            socket_error == 0) {
          fd = candidate;
        }
      }
      if (fd >= 0) {
        break;
      }
      close(candidate);
    }
    freeaddrinfo(resolved);

    if (fd < 0) {
      result.ok = false;
      result.error = "tcp connect failed";
      return result;
    }
  } else {
    result.ok = false;
    result.error = "unsupported transport: " + options.transport;
    return result;
  }

  if (!set_nonblocking(fd)) {
    result.ok = false;
    result.error = "failed to set socket nonblocking";
    close(fd);
    return result;
  }

  std::string error;
  if (!options.send_data.empty() && !write_all(fd, options.send_data, deadline, &error)) {
    result.ok = false;
    result.timed_out = error.find("timeout") != std::string::npos;
    result.error = error;
    close(fd);
    return result;
  }
  shutdown(fd, SHUT_WR);

  bool eof = false;
  bool overflow = false;
  while (!eof) {
    const int timeout = remaining_ms(deadline);
    if (timeout <= 0) {
      result.timed_out = true;
      break;
    }
    const int ready = wait_for(fd, POLLIN, timeout);
    if (ready == 0) {
      result.timed_out = true;
      break;
    }
    if (ready < 0) {
      if (errno == EINTR) {
        continue;
      }
      result.ok = false;
      result.error = std::string("poll failed: ") + std::strerror(errno);
      break;
    }
    read_available(fd, &result.stdout_data, options.max_receive, &eof, &overflow);
    if (overflow) {
      result.ok = false;
      result.error = "socket response exceeded max_receive";
      break;
    }
  }
  close(fd);

  if (result.timed_out) {
    result.ok = false;
    result.error = "socket timed out";
  }
  return result;
}

}  // namespace pyinframe
