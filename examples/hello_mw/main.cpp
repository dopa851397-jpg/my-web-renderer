// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW-4 proof executable: links against libmw_demo_lib.a produced by MW and
// prints a deterministic line that tests assert on.

#include <iostream>

#include "greeter.h"

int main() {
  std::cout << mw_demo::Greet("Ultra Desktop Framework") << std::endl;
  return 0;
}
// proof P3
