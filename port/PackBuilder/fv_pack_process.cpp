// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Chris Bailey
// Part of Peregrine, a cross-platform port of FalconView(tm).
// See COPYING.LESSER and NOTICE.md for the full licensing picture.

#include "fv_pack_process.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

// iOS and Mac Catalyst do not allow an app to start other programs.
#if defined(_WIN32) || (defined(__APPLE__) && TARGET_OS_IPHONE)
#define FV_PACK_NO_SPAWN 1
#endif

#ifdef FV_PACK_NO_SPAWN

namespace fv {
namespace pack {

Status RunProcess(const std::vector<std::string>&, const std::string&, const std::function<bool()>&,
                  ProcessResult*, size_t) {
  return Status::Error(kUnsupported, "running external tools is not supported on this platform");
}

}  // namespace pack
}  // namespace fv

#else

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstring>
#include <deque>
#include <thread>

extern char** environ;

namespace fv {
namespace pack {

namespace {

/** Splits output into lines as it arrives; a carriage return also ends a line (progress bars). */
class TailBuffer {
 public:
  explicit TailBuffer(size_t keep) : keep_(keep == 0 ? 1 : keep) {}

  void Add(const char* data, size_t n) {
    for (size_t i = 0; i < n; ++i) {
      const char c = data[i];
      if (c == '\n' || c == '\r') {
        Flush();
      } else {
        partial_ += c;
      }
    }
  }

  std::vector<std::string> Take() {
    Flush();
    return std::vector<std::string>(lines_.begin(), lines_.end());
  }

 private:
  void Flush() {
    if (partial_.find_first_not_of(" \t") == std::string::npos) {
      partial_.clear();
      return;
    }
    lines_.push_back(std::move(partial_));
    partial_.clear();
    while (lines_.size() > keep_) lines_.pop_front();
  }

  size_t keep_;
  std::string partial_;
  std::deque<std::string> lines_;
};

/** Reads whatever is waiting on `fd`; false once the write end is closed. */
bool Drain(int fd, TailBuffer* tail) {
  char buf[4096];
  for (;;) {
    const ssize_t n = read(fd, buf, sizeof buf);
    if (n > 0) {
      tail->Add(buf, static_cast<size_t>(n));
      continue;
    }
    if (n == 0) return false;
    return errno == EAGAIN || errno == EINTR;
  }
}

}  // namespace

Status RunProcess(const std::vector<std::string>& argv, const std::string& cwd,
                  const std::function<bool()>& keep_going, ProcessResult* result, size_t tail_lines) {
  if (argv.empty()) return Status::Error(kInvalidArg, "no program to run");
  int fds[2];
  if (pipe(fds) != 0) return Status::Error(kIoError, std::string("pipe: ") + std::strerror(errno));
  fcntl(fds[0], F_SETFD, FD_CLOEXEC);
  fcntl(fds[0], F_SETFL, fcntl(fds[0], F_GETFL) | O_NONBLOCK);

  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
  posix_spawn_file_actions_adddup2(&actions, fds[1], STDERR_FILENO);
  posix_spawn_file_actions_addclose(&actions, fds[1]);
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  // The _np form is what glibc and older macOS have; macOS 26 deprecates it
  // in favour of the POSIX 2024 name, which older systems lack.
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#endif
  if (!cwd.empty()) posix_spawn_file_actions_addchdir_np(&actions, cwd.c_str());
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

  std::vector<char*> args;
  for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
  args.push_back(nullptr);

  pid_t pid = 0;
  const int err = posix_spawn(&pid, argv[0].c_str(), &actions, nullptr, args.data(), environ);
  posix_spawn_file_actions_destroy(&actions);
  close(fds[1]);
  if (err != 0) {
    close(fds[0]);
    const std::string where = cwd.empty() ? std::string() : " in " + cwd;
    return Status::Error(err == ENOENT || err == EACCES ? kNotFound : kIoError,
                         "cannot run " + argv[0] + where + ": " + std::strerror(err));
  }

  TailBuffer tail(tail_lines);
  bool open = true;
  bool cancelled = false;
  int wstatus = 0;
  for (;;) {
    if (open) {
      pollfd p{fds[0], POLLIN, 0};
      poll(&p, 1, 100);
      open = Drain(fds[0], &tail);
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    const pid_t done = waitpid(pid, &wstatus, WNOHANG);
    if (done == pid) break;
    if (keep_going && !keep_going()) {
      cancelled = true;
      kill(pid, SIGTERM);
      // A tool that ignores SIGTERM gets SIGKILL after two seconds.
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (waitpid(pid, &wstatus, WNOHANG) != pid) {
        if (std::chrono::steady_clock::now() > deadline) {
          kill(pid, SIGKILL);
          waitpid(pid, &wstatus, 0);
          break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      break;
    }
  }
  // Output written just before exit is still in the pipe.
  Drain(fds[0], &tail);
  close(fds[0]);

  if (result) {
    result->exit_code = WIFEXITED(wstatus) ? WEXITSTATUS(wstatus) : -1;
    result->signal = WIFSIGNALED(wstatus) ? WTERMSIG(wstatus) : 0;
    result->tail = tail.Take();
  }
  if (cancelled) return Status::Error(kInterrupted, "cancelled");
  return Status::Ok();
}

}  // namespace pack
}  // namespace fv

#endif  // FV_PACK_NO_SPAWN
