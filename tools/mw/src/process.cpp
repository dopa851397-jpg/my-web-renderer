// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "platform_process.h"

#include <cstdlib>

#ifdef _WIN32

// MW-9: the Windows process backend (this was the stub that made every
// `mw build` on windows-latest fail the instant bootstrap finally produced
// an mw.exe - run 47190524684, step "Build Windows V8 targets").
//
// Design mirrors the POSIX path below, semantics for semantics:
//  - one anonymous pipe, child stdout+stderr merged (compile.cpp parses
//    /showIncludes notes from |output| to build .d files);
//  - a reader THREAD does the blocking ReadFile drain so the wait loop can
//    poll the process handle on a 20 ms tick with a monotonic deadline -
//    the same anti-starvation rules the POSIX wait loop learned the hard
//    way (no iteration-counter budgets, no tight spins);
//  - timeout = TerminateProcess on the direct child, plus a KILL_ON_JOB_CLOSE
//    job object so grandchildren (mt.exe, cl.exe children) cannot outlive
//    the timeout;
//  - the environment is the inherited block with ProcessOptions::env applied
//    case-insensitively (Windows env vars are case-insensitive);
//  - argv[0] PATH resolution is CreateProcessW's own search order, matching
//    the execvp-then-execv fallback on POSIX.
//
// std::thread is safe to use here precisely because src/platform_process.h
// is no longer named process.h (the CRT-shadowing bug fixed in 36caefcd9).

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <sstream>
#include <string.h>
#include <thread>

namespace mw {
namespace {

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                              nullptr, 0);
  if (n <= 0) return std::wstring();
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()),
                      w.data(), n);
  return w;
}

std::string WideToUtf8(const std::wstring& w) {
  if (w.empty()) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                              nullptr, 0, nullptr, nullptr);
  if (n <= 0) return std::string();
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(),
                      n, nullptr, nullptr);
  return s;
}

// CreateProcess command-line quoting (the CommandLineToArgvW rules): wrap in
// quotes when the argument holds whitespace or a quote; double every
// backslash run that precedes a quote and escape embedded quotes.
std::wstring QuoteArg(const std::wstring& a) {
  if (a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
  std::wstring out;
  out.push_back(L'"');
  size_t bs = 0;
  for (wchar_t ch : a) {
    if (ch == L'\\') {
      bs++;
      continue;
    }
    if (ch == L'"') {
      out.append(bs * 2, L'\\');
      out.push_back(L'"');
      bs = 0;
      continue;
    }
    out.append(bs, L'\\');
    out.push_back(ch);
    bs = 0;
  }
  out.append(bs * 2, L'\\');
  out.push_back(L'"');
  return out;
}

std::wstring FormatErrorW(DWORD err) {
  wchar_t* msg = nullptr;
  FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                     FORMAT_MESSAGE_IGNORE_INSERTS,
                 nullptr, err, 0, reinterpret_cast<wchar_t*>(&msg), 0, nullptr);
  std::wstring w = msg ? msg : L"";
  if (msg) LocalFree(msg);
  while (!w.empty() && (w.back() == L'\r' || w.back() == L'\n')) w.pop_back();
  return w;
}

std::string FormatLastError(const char* what) {
  wchar_t* msg = nullptr;
  DWORD err = GetLastError();
  FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                     FORMAT_MESSAGE_IGNORE_INSERTS,
                 nullptr, err, 0, reinterpret_cast<wchar_t*>(&msg), 0, nullptr);
  std::wstring w = msg ? msg : L"";
  if (msg) LocalFree(msg);
  while (!w.empty() && (w.back() == L'\r' || w.back() == L'\n')) w.pop_back();
  std::ostringstream os;
  os << what << " (err " << err << "): " << WideToUtf8(w);
  return os.str();
}

}  // namespace

bool PlatformProcessSupported() { return true; }

ProcessResult RunProcess(const std::vector<std::string>& argv,
                         const ProcessOptions& options) {
  ProcessResult result;
  if (argv.empty()) {
    result.error = "empty argv";
    return result;
  }

  // ---- Command line (UTF-16; CreateProcessW may modify it in place).
  std::wstring cmd;
  for (size_t i = 0; i < argv.size(); ++i) {
    if (i) cmd.push_back(L' ');
    cmd += QuoteArg(Utf8ToWide(argv[i]));
  }
  std::wstring cwd_w = options.cwd.empty() ? std::wstring()
                                           : Utf8ToWide(options.cwd);

  // ---- Environment block: inherited entries with overrides applied, then
  // serialized with the documented termination: each entry NUL-terminated
  // AND one extra trailing NUL (double-NUL block) for CreateProcessW.
  std::vector<std::wstring> env_entries;
  {
    LPWSTR src = GetEnvironmentStringsW();
    if (src) {
      for (LPWSTR e = src; *e != L'\0';) {
        env_entries.emplace_back(e);
        e += wcslen(e) + 1;
      }
      FreeEnvironmentStringsW(src);
    }
  }
  for (const auto& kv : options.env) {
    std::wstring wk = Utf8ToWide(kv.first);
    std::wstring entry = wk + L"=" + Utf8ToWide(kv.second);
    size_t eq = entry.find(L'=');
    bool replaced = false;
    for (size_t i = 0; i < env_entries.size(); ++i) {
      size_t e2 = env_entries[i].find(L'=');
      if (e2 != std::wstring::npos && e2 > 0 &&
          _wcsicmp(env_entries[i].substr(0, e2).c_str(), wk.c_str()) == 0) {
        env_entries[i] = entry;
        replaced = true;
        break;
      }
    }
    if (!replaced) env_entries.push_back(entry);
  }
  std::wstring env_block;
  if (!options.env.empty()) {
    for (const std::wstring& e : env_entries) {
      // MW-9 / err 87 hardening: the inherited block carries empty-name
      // pseudo-entries ("=(C:=D:\a\...)"). The documented CreateProcessW
      // format is NAME=VALUE strings; a validator that rejects empty names
      // would fail the whole block with ERROR_INVALID_PARAMETER. They are
      // current-drive mappings only - skip them in the custom block.
      if (!e.empty() && e[0] == L'=') continue;
      env_block += e;
      env_block.push_back(L'\0');
    }
    env_block.push_back(L'\0');  // the documented second terminator
  }
  // The engine never sets ProcessOptions::env (checked: compile.cpp /
  // codegen.cpp only set cwd+timeout), so every build-tool probe runs with
  // lpEnvironment=NULL - the parent's block verbatim. A hand-built block is
  // the prime suspect for the err-87 wall (run 47313895845: "CreateProcess
  // failed (err 87): The parameter is incorrect" on ALL probes).
  LPWSTR env_ptr = (env_block.empty()) ? nullptr : &env_block[0];

  // ---- Output pipe: child stdout+stderr -> read handle.
  SECURITY_ATTRIBUTES sa;
  sa.nLength = sizeof(sa);
  sa.lpSecurityDescriptor = nullptr;
  sa.bInheritHandle = TRUE;
  HANDLE rd = nullptr;
  HANDLE wr = nullptr;
  if (!CreatePipe(&rd, &wr, &sa, 0)) {
    result.error = FormatLastError("CreatePipe failed");
    return result;
  }
  SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

  // ---- Job object: KILL_ON_JOB_CLOSE so a timeout cannot orphan
  // grandchildren (cl.exe/mt.exe children) that still hold the write end.
  HANDLE job = CreateJobObjectW(nullptr, nullptr);
  bool job_ok = false;
  if (job) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
    memset(&jeli, 0, sizeof(jeli));
    jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    job_ok = SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                     &jeli, sizeof(jeli)) != FALSE;
    if (!job_ok) {
      CloseHandle(job);
      job = nullptr;
    }
  }

  // stdin: the NUL device (the child must never block reading the console).
  // Inheritable + fail-fast: run 47313895845 proved every CreateProcessW
  // probe fails with err 87 (ERROR_INVALID_PARAMETER) on windows-latest;
  // the two non-textbook parameters are eliminated here (custom env block
  // -> NULL unless overrides exist; stdin handle -> never NULL).
  SECURITY_ATTRIBUTES nul_sa;
  nul_sa.nLength = sizeof(nul_sa);
  nul_sa.lpSecurityDescriptor = nullptr;
  nul_sa.bInheritHandle = TRUE;
  HANDLE nul_in = CreateFileW(L"NUL", GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, &nul_sa,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (nul_in == INVALID_HANDLE_VALUE) {
    // Never pass a NULL/invalid handle under STARTF_USESTDHANDLES (a second
    // err-87 source: GetStdHandle(STD_INPUT_HANDLE) is NULL in service
    // contexts). Fail loudly instead.
    DWORD e = GetLastError();
    CloseHandle(wr);
    if (job) CloseHandle(job);
    CloseHandle(rd);
    SetLastError(e);
    result.error = FormatLastError("cannot open NUL for child stdin");
    return result;
  }

  STARTUPINFOW si;
  memset(&si, 0, sizeof(si));
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdInput = nul_in;  // guaranteed valid (fail-fast above)
  si.hStdOutput = wr;
  si.hStdError = wr;

  PROCESS_INFORMATION pi;
  memset(&pi, 0, sizeof(pi));
  std::wstring env_desc = env_ptr ? L"custom" : L"inherit";
  BOOL spawned = CreateProcessW(
      nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, env_ptr,
      cwd_w.empty() ? nullptr : &cwd_w[0], &si, &pi);
  DWORD spawn_err = GetLastError();
  if (!spawned) {
    // One conservative retry without CREATE_NO_WINDOW: if the flag
    // combination is the rejected parameter, this succeeds and names it.
    memset(&pi, 0, sizeof(pi));
    spawned = CreateProcessW(
        nullptr, &cmd[0], nullptr, nullptr, TRUE, 0, env_ptr,
        cwd_w.empty() ? nullptr : &cwd_w[0], &si, &pi);
  }

  CloseHandle(nul_in);
  // The parent's copy of the write end MUST go before anyone waits on EOF.
  CloseHandle(wr);
  wr = nullptr;

  if (!spawned) {
    if (job) CloseHandle(job);
    CloseHandle(rd);
    SetLastError(spawn_err);
    std::ostringstream os;
    os << "CreateProcess failed (err " << spawn_err << "): "
       << WideToUtf8(FormatErrorW(spawn_err)) << " [argv0=" << argv[0]
       << " env=" << WideToUtf8(env_desc) << " stdin=nul flags=NO_WINDOW,then-0]";
    result.error = os.str();
    return result;
  }
  if (job) AssignProcessToJobObject(job, pi.hProcess);
  CloseHandle(pi.hThread);
  result.started = true;

  // ---- Reader thread: blocking drain until EOF (child exit closes the
  // last write handle). The wait loop only polls the process handle.
  std::string drained;
  std::thread reader([&rd, &drained]() {
    char buf[4096];
    DWORD n = 0;
    while (ReadFile(rd, buf, sizeof(buf), &n, nullptr) && n > 0)
      drained.append(buf, n);
  });

  // ---- Wait loop (monotonic deadline, 20 ms ticks - POSIX lessons).
  auto monotonic_ms = []() -> long long {
    return static_cast<long long>(GetTickCount64());
  };
  const long long started_ms = monotonic_ms();
  const long long deadline_ms =
      options.timeout_sec > 0
          ? started_ms + static_cast<long long>(options.timeout_sec) * 1000
          : 0;
  bool timed_out = false;
  for (;;) {
    DWORD w = WaitForSingleObject(pi.hProcess, 20);
    if (w == WAIT_OBJECT_0) break;
    if (deadline_ms && monotonic_ms() > deadline_ms) {
      timed_out = true;
      TerminateProcess(pi.hProcess, 1);
      WaitForSingleObject(pi.hProcess, 5000);
      break;
    }
  }

  if (!timed_out) {
    DWORD ec = 0;
    if (GetExitCodeProcess(pi.hProcess, &ec)) result.exit_code = static_cast<int>(ec);
  }
  result.timed_out = timed_out;

  CloseHandle(pi.hProcess);
  // Close the job handle FIRST: KILL_ON_JOB_CLOSE then reaps any
  // grandchild that still holds the pipe's write end, guaranteeing EOF so
  // the reader cannot block the join below (a raced CancelSynchronousIo
  // alone would not).
  if (job) CloseHandle(job);
  // Wake the reader if no EOF arrived yet (CancelSynchronousIo is the
  // documented way to fail a pending synchronous ReadFile), then join so
  // |drained| is complete before it is moved into the result.
  CancelSynchronousIo(rd);
  reader.join();
  result.output = std::move(drained);

  CloseHandle(rd);
  return result;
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