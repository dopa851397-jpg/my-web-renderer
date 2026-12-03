// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW Content-Addressed Store (CAS): Bazel-style local object cache.
// Layout: <root>/objects/<first-2-hex>/<full-hex>
// Blobs are immutable; Put deduplicates by content hash. This is the local
// half of a future remote-cache design (Buck2/BuildXL inspired): same bytes,
// one copy, addressable by sha256.

#ifndef MW_SRC_CAS_H_
#define MW_SRC_CAS_H_

#include <cstdint>
#include <string>

namespace mw {

class Cas {
 public:
  explicit Cas(std::string root) : root_(std::move(root)) {}

  const std::string& root() const { return root_; }

  // Stores |data| (if not already present) and returns its sha256 hex.
  // Returns empty string on I/O failure.
  std::string Put(const std::string& data);

  // Stores a file by content (streams would be nicer; files here are small).
  std::string PutFile(const std::string& path);

  bool Has(const std::string& sha256_hex) const;

  // Loads a blob; false if absent/unreadable.
  bool Get(const std::string& sha256_hex, std::string* out) const;

  // On-disk path of a blob (whether or not it exists).
  std::string BlobPath(const std::string& sha256_hex) const;

  // Materializes |BlobPath(hash)| to |dest| only if dest content differs.
  // Returns: 0 = copied (changed), 1 = already identical (untouched),
  // -1 = error.
  int Materialize(const std::string& sha256_hex, const std::string& dest) const;

  // Purges all blobs (cache clean). Returns bytes freed (approx).
  uint64_t Purge();

  size_t blob_count() const;

 private:
  std::string root_;
};

}  // namespace mw

#endif  // MW_SRC_CAS_H_