// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "process.h"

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
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>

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

  pid_t pid = fork();
  if (pid < 0) {
    result.error = std::string("fork failed: ") + std::strerror(errno);
    close(pipe_fd[0]);
    close(pipe_fd[1]);
    return result;
  }
  if (pid == 0) {
    // Child.
    close(pipe_fd[0]);
    dup2(pipe_fd[1], STDOUT_FILENO);
    dup2(pipe_fd[1], STDERR_FILENO);
    close(pipe_fd[1]);
    if (!options.cwd.empty()) {
      if (chdir(options.cwd.c_str()) != 0) _exit(127);
    }
    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (auto& a : argv) cargv.push_back(const_cast<char*>(a.c_str()));
    cargv.push_back(nullptr);
    std::vector<char*> cenv;
    cenv.reserve(env_strings.size() + 1);
    for (auto& e : env_strings) cenv.push_back(const_cast<char*>(e.c_str()));
    cenv.push_back(nullptr);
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

  std::string output;
  std::array<char, 4096> buf;
  bool timed_out = false;
  long elapsed_ms = 0;
  const long kPollIntervalMs = 50;
  for (;;) {
    struct pollfd pfd;
    pfd.fd = pipe_fd[0];
    pfd.events = POLLIN;
    pfd.revents = 0;
    int pr = poll(&pfd, 1, kPollIntervalMs);
    if (pr > 0 && (pfd.revents & POLLIN)) {
      ssize_t n = read(pipe_fd[0], buf.data(), buf.size());
      if (n > 0) {
        output.append(buf.data(), static_cast<size_t>(n));
        continue;
      }
      if (n == 0) break;  // EOF (child closed write end)
      if (n < 0 && errno != EINTR) break;
    }
    int status = 0;
    pid_t done = waitpid(pid, &status, WNOHANG);
    if (done == pid) {
      // Drain remaining output.
      for (;;) {
        ssize_t n = read(pipe_fd[0], buf.data(), buf.size());
        if (n > 0) { output.append(buf.data(), static_cast<size_t>(n)); continue; }
        break;
      }
      close(pipe_fd[0]);
      if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
      else if (WIFSIGNALED(status)) result.exit_code = 128 + WTERMSIG(status);
      result.output = std::move(output);
      return result;
    }
    elapsed_ms += kPollIntervalMs;
    if (options.timeout_sec > 0 &&
        elapsed_ms > static_cast<long>(options.timeout_sec) * 1000) {
      timed_out = true;
      kill(pid, SIGKILL);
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