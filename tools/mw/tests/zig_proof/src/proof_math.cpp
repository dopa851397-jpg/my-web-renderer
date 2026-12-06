#include "proof_math.h"

namespace zigproof {

int mul(int a, int b) { return a * b; }

Point midpoint(const Point& a, const Point& b) {
  return Point{add(a.x, b.x) / 2, add(a.y, b.y) / 2};
}

}  // namespace zigproof
