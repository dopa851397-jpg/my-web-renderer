// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW-4 proof target: a tiny static library + executable compiled and linked
// BY MW itself (`mw build`), verifying the C++ backend end-to-end on the
// host toolchain. Not part of the engine.

#ifndef EXAMPLES_HELLO_MW_GREETER_H_
#define EXAMPLES_HELLO_MW_GREETER_H_

#include <string>

namespace mw_demo {

// Returns a greeting for |name|, prefixed by the build stamp so tests can
// prove the binary was (re)produced by MW.
std::string Greet(const std::string& name);

// The MW_BUILD_STAMP define is injected by the build manifest; the library
// falls back to "unknown" when compiled without it.
const char* BuildStamp();

}  // namespace mw_demo

#endif  // EXAMPLES_HELLO_MW_GREETER_H_
