// Copyright 2026 Google LLC
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include "checker/internal/proto_type_mask.h"

#include <string>
#include <vector>

#include "absl/strings/str_join.h"
#include "absl/strings/substitute.h"
#include "checker/internal/field_path.h"

namespace cel::checker_internal {

std::string ProtoTypeMask::DebugString() const {
  // Represent each FieldPath by its path because it is easiest to read.
  std::vector<std::string> paths;
  paths.reserve(field_paths_.size());
  for (const FieldPath& field_path : field_paths_) {
    paths.emplace_back(field_path.GetPath());
  }
  return absl::Substitute(
      "ProtoTypeMask { type name: '$0', field paths: { '$1' } }", type_name_,
      absl::StrJoin(paths, "', '"));
}

}  // namespace cel::checker_internal
