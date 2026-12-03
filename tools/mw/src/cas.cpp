// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "cas.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include "filehash.h"
#include "sha256.h"

namespace fs = std::filesystem;

namespace mw {

std::string Cas::BlobPath(const std::string& sha256_hex) const {
  if (sha256_hex.size() < 3) return {};
  return (fs::path(root_) / "objects" / sha256_hex.substr(0, 2) /
          sha256_hex.substr(2))
      .string();
}

bool Cas::Has(const std::string& sha256_hex) const {
  std::error_code ec;
  return fs::exists(BlobPath(sha256_hex), ec);
}

std::string Cas::Put(const std::string& data) {
  const std::string hash = Sha256Hex(data);
  if (Has(hash)) return hash;
  const std::string path = BlobPath(hash);
  std::error_code ec;
  fs::create_directories(fs::path(path).parent_path(), ec);
  // Write-then-rename for atomicity (concurrent readers never see partials).
  const std::string tmp = path + ".tmp" + std::to_string(
      reinterpret_cast<uintptr_t>(&data) % 100003);
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return {};
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!f) {
      fs::remove(tmp);
      return {};
    }
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    fs::remove(tmp);
    return {};
  }
  return hash;
}

std::string Cas::PutFile(const std::string& path) {
  std::string data;
  if (!ReadFileBytes(path, &data)) return {};
  return Put(data);
}

bool Cas::Get(const std::string& sha256_hex, std::string* out) const {
  return ReadFileBytes(BlobPath(sha256_hex), out);
}

int Cas::Materialize(const std::string& sha256_hex, const std::string& dest) const {
  std::string dest_data;
  bool have_dest = ReadFileBytes(dest, &dest_data);
  if (have_dest && Sha256Hex(dest_data) == sha256_hex) return 1;  // identical
  std::string blob;
  if (!Get(sha256_hex, &blob)) return -1;
  std::error_code ec;
  fs::create_directories(fs::path(dest).parent_path(), ec);
  std::ofstream f(dest, std::ios::binary | std::ios::trunc);
  if (!f) return -1;
  f.write(blob.data(), static_cast<std::streamsize>(blob.size()));
  return f ? 0 : -1;
}

uint64_t Cas::Purge() {
  std::error_code ec;
  uint64_t freed = 0;
  fs::path objects = fs::path(root_) / "objects";
  if (fs::is_directory(objects, ec)) {
    for (fs::recursive_directory_iterator it(objects,
                                             fs::directory_options::skip_permission_denied, ec),
         end; it != end; it.increment(ec)) {
      if (ec) break;
      if (it->is_regular_file(ec)) {
        std::error_code ecs;
        auto size = fs::file_size(it->path(), ecs);
        fs::remove(it->path(), ecs);
        if (!ecs) freed += size;
      }
    }
  }
  fs::remove_all(objects, ec);
  return freed;
}

size_t Cas::blob_count() const {
  std::error_code ec;
  size_t n = 0;
  fs::path objects = fs::path(root_) / "objects";
  if (!fs::is_directory(objects, ec)) return 0;  // fresh store: no blobs
  for (fs::recursive_directory_iterator it(objects,
                                           fs::directory_options::skip_permission_denied, ec),
       end; it != end; it.increment(ec)) {
    if (ec) break;
    if (it->is_regular_file(ec)) ++n;
  }
  return n;
}

}  // namespace mw