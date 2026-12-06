#include "string_util.h"

#include <algorithm>
#include <cctype>

namespace zigproof {

std::string shout(const std::string& s) {
  std::string r = s;
  // C++20 ranges.
  std::ranges::transform(r, r.begin(),
                         [](unsigned char c) { return std::toupper(c); });
  return r;
}

int count_vowels(const std::string& s) {
  return static_cast<int>(std::ranges::count_if(s, [](char c) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' ||
           c == 'A' || c == 'E' || c == 'I' || c == 'O' || c == 'U';
  }));
}

}  // namespace zigproof
