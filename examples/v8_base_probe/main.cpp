// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW-6b probe: the first real V8 (js_engine component) translation units
// compiled, archived and linked by MW itself on this host. Calls real
// out-of-line V8 code (v8::base::bits, v8::base::g_abort_mode) and verifies
// the documented semantics; exit code 0 = verified.

#include <cstdint>
#include <cstdio>

#include "src/base/abort-mode.h"
#include "src/base/bits.h"

int main() {
  const std::int32_t q = v8::base::bits::SignedDiv32(17, 5);
  const std::int64_t q64 = v8::base::bits::SignedDiv64(-19, 4);
  const std::int32_t z = v8::base::bits::SignedDiv32(7, 0);
  std::printf("v8_base probe: SignedDiv32(17,5)=%d SignedDiv64(-19,4)=%lld "
              "SignedDiv32(7,0)=%d g_abort_mode=%d\n",
              q, static_cast<long long>(q64), z,
              static_cast<int>(v8::base::g_abort_mode));
  const bool ok = (q == 3) && (q64 == -4) && (z == 0);
  std::printf("v8_base probe: %s\n", ok ? "VERIFIED" : "MISMATCH");
  return ok ? 0 : 1;
}