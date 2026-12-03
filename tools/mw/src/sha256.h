// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Compact SHA-256 (FIPS 180-4) for MW build fingerprints. Public domain
// reference algorithm implementation, no external dependencies.

#ifndef MW_SRC_SHA256_H_
#define MW_SRC_SHA256_H_

#include <cstdint>
#include <string>

namespace mw {

// Returns the lowercase hex SHA-256 digest of |data|.
std::string Sha256Hex(const std::string& data);

// Streaming helper (optional use).
class Sha256 {
 public:
  Sha256();
  void Update(const std::string& data);
  std::string FinalHex();

 private:
  void Transform(const uint8_t* block, size_t num_blocks);
  uint32_t h_[8];
  uint64_t len_ = 0;
  uint8_t buf_[64] = {0};
  size_t buf_len_ = 0;
};

}  // namespace mw

#endif  // MW_SRC_SHA256_H_