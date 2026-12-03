// Copyright 2026 The Ultra Desktop Framework Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MW Build Fingerprint: deterministic identification of a build plan.
// Same inputs (manifest bytes + registry bytes + resolution) always produce
// the same fingerprint hash; any change in selection, features, or order
// changes it.

#ifndef MW_SRC_FINGERPRINT_H_
#define MW_SRC_FINGERPRINT_H_

#include <string>

#include "json.h"
#include "manifest.h"
#include "resolve.h"

namespace mw {

struct Fingerprint {
  std::string hash;  // sha256 hex of the canonical payload
  Json json;         // full fingerprint document (canonical structure)

  std::string ToJsonString(int indent = 2) const { return json.Dump(indent); }
};

// Computes the fingerprint for a resolved plan + its inputs.
// manifest_bytes / registry_bytes are the raw file contents (hashed as-is so
// formatting changes are detectable too).
// codegen_outputs_hash: optional aggregate hash of the MW codegen state
// (MW-2). When provided, the fingerprint covers the generated-code state as
// well (schema mw-fingerprint-v2); when empty, v1 semantics are preserved.
Fingerprint ComputeFingerprint(const ProjectManifest& pm,
                               const Registry& registry, const Plan& plan,
                               const std::string& manifest_bytes,
                               const std::string& registry_bytes,
                               const std::string& codegen_outputs_hash = "");

}  // namespace mw

#endif  // MW_SRC_FINGERPRINT_H_