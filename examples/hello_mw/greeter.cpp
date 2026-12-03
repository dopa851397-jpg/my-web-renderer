// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "greeter.h"

namespace mw_demo {

std::string Greet(const std::string& name) {
  return "Hi, " + name + " (stamp: " + BuildStamp() + ")";
}

const char* BuildStamp() {
#ifdef MW_BUILD_STAMP
  return MW_BUILD_STAMP;
#else
  return "unknown";
#endif
}

}  // namespace mw_demo