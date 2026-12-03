// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "platform_process.h"

#include <cstdlib>

#ifdef _WIN32

namespace mw {

bool PlatformProcessSupported() { return false; }

ProcessResult RunProcess(const std::vector<std::string>&,
                         const ProcessOptions&) {
  ProcessResult r;
  r.error =
      "Windows process backend not yet implemented (lands with MW-4; "
      "CreateProcess + response files + job objects).";
  return r;
}

}  // namespace mw

#else  // POSIX

#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <mutex>

extern char** environ;

namespace mw {

bool PlatformProcessSupported() { return true; }

ProcessResult RunProcess(const std::vector<std::string>& argv,
                         const ProcessOptions& options) {
  ProcessResult result;
  if (argv.empty()) {
    result.error = "empty argv";
    return result;
  }

  int pipe_fd[2];
  if (pipe(pipe_fd) != 0) {
    result.error = std::string("pipe failed: ") + std::strerror(errno);
    return result;
  }

  // Build environ list.
  std::vector<std::string> env_strings;
  for (const auto& [k, v] : options.env) env_strings.push_back(k + "=" + v);
  // Inherit the rest.
  for (char** e = environ; *e; ++e) {
    std::string entry(*e);
    auto eq = entry.find('=');
    if (eq == std::string::npos) continue;
    std::string key = entry.substr(0, eq);
    if (!options.env.count(key)) env_strings.push_back(entry);
  }

  // MW-8: `mw build --jobs N` compiles from several threads, so RunProcess
  // can be called concurrently. fork() in a multithreaded process is only
  // safe when the child touches nothing the parent held at fork time, so:
  //   1. the child's argv/env arrays are built HERE, in the parent — the
  //      child path below is allocation-free up to exec;
  //   2. the fork() call itself is serialized by a process-wide mutex.
  std::vector<char*> cargv;
  cargv.reserve(argv.size() + 1);
  for (const auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
  cargv.push_back(nullptr);
  std::vector<char*> cenv;
  cenv.reserve(env_strings.size() + 1);
  for (const auto& e : env_strings)
    cenv.push_back(const_cast<char*>(e.c_str()));
  cenv.push_back(nullptr);

  pid_t pid;
  {
    static std::mutex fork_mutex;
    fork_mutex.lock();
    pid = fork();
    if (pid != 0) fork_mutex.unlock();
    // The child deliberately does NOT unlock: the inherited mutex copy is
    // never used again on the child path (no allocations, straight to exec),
    // and unlocking a mutex owned by a thread that does not exist in the
    // child would be worse than leaving it.
  }
  if (pid < 0) {
    result.error = std::string("fork failed: ") + std::strerror(errno);
    close(pipe_fd[0]);
    close(pipe_fd[1]);
    return result;
  }
  if (pid == 0) {
    // Child (allocation-free path: only close/dup2/chdir/environ/exec).
    close(pipe_fd[0]);
    dup2(pipe_fd[1], STDOUT_FILENO);
    dup2(pipe_fd[1], STDERR_FILENO);
    close(pipe_fd[1]);
    if (!options.cwd.empty()) {
      if (chdir(options.cwd.c_str()) != 0) _exit(127);
    }
    // Apply the merged environment to the child (execvp/execv inherit the
    // global `environ`, so it must be rebound first).
    environ = cenv.data();
    execvp(cargv[0], cargv.data());
    // Fallback: try execv with the literal path.
    execv(cargv[0], cargv.data());
    _exit(126);
  }

  // Parent.
  close(pipe_fd[1]);
  result.started = true;

  // Wait loop design notes (hardened after a real starvation bug):
  //  - Timeouts use a monotonic wall clock, never an iteration counter: a
  //    counter-based budget can expire "instantly" when poll returns
  //    immediately, killing healthy children.
  //  - POLLHUP/POLLERR/POLLNVAL are treated like readability: drain the
  //    pipe, then reap. EOF (read==0) means every writer is gone.
  //  - Whenever the loop cannot make progress (EOF but child not reaped
  //    yet, or non-POLLIN events), it sleeps 1ms instead of spinning: a
  //    tight poll/waitpid spin can starve the child of CPU under cgroup
  //    CPU limits (observed: child stuck in state R with zero CPU time
  //    while the parent spun), which deadlocks the wait until timeout.
  auto monotonic_ms = []() -> long long {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000 + ts.tv_nsec / 1000000;
  };
  const long long started_ms = monotonic_ms();
  const long long deadline_ms =
      options.timeout_sec > 0
          ? started_ms + static_cast<long long>(options.timeout_sec) * 1000
          : 0;

  std::string output;
  std::array<char, 4096> buf;
  bool timed_out = false;
  for (;;) {
    struct pollfd pfd;
    pfd.fd = pipe_fd[0];
    pfd.events = POLLIN;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, 20);
    if (pr > 0 &&
        (pfd.revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
      // Drain everything currently available.
      bool eof = false;
      for (;;) {
        ssize_t n = read(pipe_fd[0], buf.data(), buf.size());
        if (n > 0) {
          output.append(buf.data(), static_cast<size_t>(n));
          continue;
        }
        eof = (n == 0);
        break;  // 0 = EOF, <0 = EAGAIN/error
      }
      if (eof) {
        // All writers closed: the child exited (or closed its descriptors).
        // Reap without blocking; if it is not a zombie yet, yield and retry
        // (never tight-spin).
        int status = 0;
        pid_t done = waitpid(pid, &status, WNOHANG);
        if (done == pid) {
          close(pipe_fd[0]);
          if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
          else if (WIFSIGNALED(status))
            result.exit_code = 128 + WTERMSIG(status);
          result.output = std::move(output);
          return result;
        }
        if (done < 0 && errno != EINTR) {
          // Child reaped elsewhere (should not happen): status unknown.
          close(pipe_fd[0]);
          result.exit_code = -1;
          result.output = std::move(output);
          return result;
        }
        usleep(1000);  // yield CPU; child will exit on its own
        continue;
      }
      // Data was read (or spurious event): keep polling.
      continue;
    }
    if (deadline_ms && monotonic_ms() > deadline_ms) {
      timed_out = true;
      kill(pid, SIGKILL);
      int status = 0;
      waitpid(pid, &status, 0);
      break;
    }
  }
  close(pipe_fd[0]);
  int status = 0;
  waitpid(pid, &status, 0);
  result.timed_out = timed_out;
  if (!timed_out) {
    if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) result.exit_code = 128 + WTERMSIG(status);
  }
  result.output = std::move(output);
  return result;
}

}  // namespace mw

#endif  // _WIN32