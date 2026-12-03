// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Filesystem content hashing helpers for MW (incremental build + CAS).

#ifndef MW_SRC_FILEHASH_H_
#define MW_SRC_FILEHASH_H_

#include <cstdint>
#include <string>
#include <vector>

namespace mw {

struct FileStamp {
  std::string sha256;  // content hash (hex)
  uint64_t size = 0;
  bool exists = false;
};

// Hashes a single file's content. Missing/unreadable => exists=false.
FileStamp HashFile(const std::string& path);

// Recursively lists all regular files under |root| (sorted, repo-relative to
// |root| using '/' separators). Skips Python bytecode caches (__pycache__/
// *.pyc) — derived, machine-local artifacts that must not affect hashes.
bool ListFilesRecursive(const std::string& root,
                        std::vector<std::string>* out_relpaths);

// Canonical hash of a directory: sha256 over sorted
// "<relpath>\n<sha256>\n<size>\n" entries. Deterministic and content-only
// (mtimes/names of parents do not participate).
FileStamp HashDir(const std::string& root);

// Canonical hash of a set of file stamps: sha256 over sorted
// "<path>\n<sha256>\n<size>\n" records. |paths| are the identity keys.
std::string HashFileSet(const std::vector<std::string>& paths,
                        const std::vector<FileStamp>& stamps);

// Hashes a list file (one repo-relative path per line; blank lines and
// lines starting with '#' ignored) and stamps every listed file.
// Returns the canonical set hash; |missing| receives paths that do not exist.
std::string HashIdlList(const std::string& list_path,
                        const std::string& base_dir,
                        std::vector<std::string>* resolved_paths,
                        std::vector<std::string>* missing);

// Reads a whole file into |out|; false if missing/unreadable.
bool ReadFileBytes(const std::string& path, std::string* out);

// Writes |data| to |path| atomically (tmp file + rename), creating parents.
bool WriteFileAtomic(const std::string& path, const std::string& data);

}  // namespace mw

#endif  // MW_SRC_FILEHASH_H_