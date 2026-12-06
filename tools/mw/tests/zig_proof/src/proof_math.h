// Zig adapter proof (cycle 14): exercises real C++20 — concepts, the
// spaceship operator, constexpr templates — through the `zig c++` driver.
#pragma once

#include <compare>
#include <concepts>

namespace zigproof {

// C++20 concept: any integral type no wider than 4 bytes.
template <typename T>
concept SmallInt = std::integral<T> && sizeof(T) <= 4;

// C++20 spaceship + defaulted equality.
struct Point {
  int x = 0;
  int y = 0;
  auto operator<=>(const Point&) const = default;
  bool operator==(const Point&) const = default;
};

// C++20 constexpr constrained template.
template <SmallInt T>
constexpr T add(T a, T b) {
  return static_cast<T>(a + b);
}

int mul(int a, int b);
Point midpoint(const Point& a, const Point& b);

}  // namespace zigproof
