#include <cstdio>

#include "proof_math.h"
#include "string_util.h"

int main() {
  using namespace zigproof;
  const int s = add(19, 23);                       // 42 (constexpr template)
  const int p = mul(6, 7);                         // 42
  const Point m = midpoint(Point{0, 0}, Point{10, 20});  // (5, 10)
  const std::string sh = shout("zig");             // "ZIG"
  const int v = count_vowels("zig compiler");      // i + o,i,e = 4
  std::printf("add=%d mul=%d mid=(%d,%d) shout=%s vowels=%d\n", s, p, m.x,
              m.y, sh.c_str(), v);
  const bool ok = (s == 42 && p == 42 && m.x == 5 && m.y == 10 &&
                   sh == "ZIG" && v == 4);
  return ok ? 0 : 1;
}
