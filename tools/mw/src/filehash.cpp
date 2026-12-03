// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "filehash.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "sha256.h"

namespace fs = std::filesystem;

namespace mw {

FileStamp HashFile(const std::string& path) {
  FileStamp stamp;
  std::ifstream f(path, std::ios::binary);
  if (!f) return stamp;
  std::ostringstream ss;
  ss << f.rdbuf();
  std::string data = ss.str();
  stamp.exists = true;
  stamp.size = data.size();
  stamp.sha256 = Sha256Hex(data);
  return stamp;
}

namespace {

// Python bytecode caches are never build inputs or outputs: they are derived,
// machine-local, and would invalidate content hashes on every run. Skip them
// (and any other common noise) so directory stamps reflect real sources only.
bool IsIgnoredRelPath(const std::string& rel) {
  if (rel.size() >= 4 && rel.compare(rel.size() - 4, 4, ".pyc") == 0)
    return true;
  size_t pos = 0;
  while (pos != std::string::npos) {
    size_t next = rel.find('/', pos);
    std::string part = rel.substr(pos, next == std::string::npos
                                           ? std::string::npos
                                           : next - pos);
    if (part == "__pycache__") return true;
    pos = (next == std::string::npos) ? std::string::npos : next + 1;
  }
  return false;
}

}  // namespace

bool ListFilesRecursive(const std::string& root,
                        std::vector<std::string>* out_relpaths) {
  std::error_code ec;
  if (!fs::is_directory(fs::path(root), ec)) return false;
  for (fs::recursive_directory_iterator it(fs::path(root),
                                           fs::directory_options::skip_permission_denied),
       end; it != end; it.increment(ec)) {
    if (ec) break;
    if (it->is_regular_file(ec) && !it->is_symlink(ec)) {
      std::string rel = fs::relative(it->path(), root, ec).generic_string();
      if (!ec && !rel.empty() && !IsIgnoredRelPath(rel))
        out_relpaths->push_back(rel);
    }
  }
  std::sort(out_relpaths->begin(), out_relpaths->end());
  return true;
}

FileStamp HashDir(const std::string& root) {
  std::vector<std::string> rels;
  if (!ListFilesRecursive(root, &rels)) {
    FileStamp s;
    s.sha256 = Sha256Hex("missing-dir:" + root);
    return s;
  }
  std::ostringstream payload;
  payload << "dir-v1\n";
  for (const auto& rel : rels) {
    FileStamp s = HashFile((fs::path(root) / rel).string());
    payload << rel << "\n" << s.sha256 << "\n" << s.size << "\n";
  }
  FileStamp out;
  out.sha256 = Sha256Hex(payload.str());
  out.size = rels.size();
  out.exists = true;
  return out;
}

std::string HashFileSet(const std::vector<std::string>& paths,
                        const std::vector<FileStamp>& stamps) {
  std::vector<std::pair<std::string, FileStamp>> joined;
  size_t n = std::min(paths.size(), stamps.size());
  joined.reserve(n);
  for (size_t i = 0; i < n; ++i) joined.emplace_back(paths[i], stamps[i]);
  std::sort(joined.begin(), joined.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  std::ostringstream payload;
  payload << "fileset-v1\n";
  for (const auto& [p, s] : joined)
    payload << p << "\n" << s.sha256 << "\n" << s.size << "\n";
  return Sha256Hex(payload.str());
}

std::string HashIdlList(const std::string& list_path,
                        const std::string& base_dir,
                        std::vector<std::string>* resolved_paths,
                        std::vector<std::string>* missing) {
  std::ifstream f(list_path, std::ios::binary);
  if (!f) {
    if (missing) missing->push_back(list_path);
    return Sha256Hex("missing-list:" + list_path);
  }
  std::string line;
  std::vector<std::string> paths;
  while (std::getline(f, line)) {
    // Trim whitespace/CR.
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' ||
                             line.back() == '\t'))
      line.pop_back();
    size_t start = line.find_first_not_of(" \t");
    if (start == std::string::npos) continue;
    line = line.substr(start);
    if (line.empty() || line[0] == '#') continue;
    paths.push_back(line);
    if (resolved_paths) resolved_paths->push_back(line);
  }
  std::vector<FileStamp> stamps;
  stamps.reserve(paths.size());
  for (const auto& p : paths) {
    std::string full = (fs::path(base_dir) / p).string();
    FileStamp s = HashFile(full);
    if (!s.exists && missing) missing->push_back(full);
    stamps.push_back(s);
  }
  return HashFileSet(paths, stamps);
}

bool ReadFileBytes(const std::string& path, std::string* out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss;
  ss << f.rdbuf();
  *out = ss.str();
  return true;
}

bool WriteFileAtomic(const std::string& path, const std::string& data) {
  std::error_code ec;
  fs::create_directories(fs::path(path).parent_path(), ec);
  std::string tmp = path + ".mwtmp";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), static_cast<std::streamsize>(data.size()));
    if (!f) return false;
  }
  fs::rename(tmp, path, ec);
  return !ec;
}

}  // namespace mw