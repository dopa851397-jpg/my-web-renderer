// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Minimal cross-platform process runner for MW.
//
// NAME: platform_process.h, NOT process.h - MSVC searches /I dirs before the
// system INCLUDE path, so a src/process.h would SHADOW the CRT <process.h>
// inside the STL's <thread> (stl/inc/thread:17 includes it; line 79 calls
// _beginthreadex). That shadowing broke every windows-latest bootstrap with
// C2039/C3861 (CI runs 47165413337..47178693988). Do not rename back.
//
// Platform status (honest):
//   - POSIX (Linux/macOS): implemented (fork/exec + pipes + timeout).
//   - Windows: implemented (MW-9) - CreateProcessW + merged stdout/stderr
//     pipe + reader thread + KILL_ON_JOB_CLOSE job object. Semantics mirror
//     the POSIX path exactly. Design is platform-neutral; only this
//     translation unit is platform-specific.

#ifndef MW_SRC_PLATFORM_PROCESS_H_
#define MW_SRC_PLATFORM_PROCESS_H_

#include <map>
#include <string>
#include <vector>

namespace mw {

struct ProcessResult {
  bool started = false;
  int exit_code = -1;
  bool timed_out = false;
  std::string output;      // combined stdout+stderr
  std::string error;       // spawn failure / not implemented
  bool ok() const { return started && !timed_out && error.empty() && exit_code == 0; }
};

struct ProcessOptions {
  std::string cwd;
  std::map<std::string, std::string> env;  // additional/overridden env vars
  int timeout_sec = 3600;
};

// Runs |argv| (argv[0] resolved via PATH when it contains no '/').
ProcessResult RunProcess(const std::vector<std::string>& argv,
                         const ProcessOptions& options);

bool PlatformProcessSupported();

}  // namespace mw

#endif  // MW_SRC_PLATFORM_PROCESS_H_