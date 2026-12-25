// SPDX-License-Identifier: GPL-3.0-or-later
// Schema 8 (ADR-024): what is valid in holes, patterns, mirrors, sweeps, lofts, drafts, imported
// parts, meshes and assemblies.
//
// Each check looks at one entity's own properties and throws Error(InvalidArgument) without its name.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "document/value.h"

namespace aiocad::doc {

// Limits that keep one step from running for hours.
constexpr int64_t kMaxCopies = 1000;
constexpr size_t kMaxSections = 20;

// The steps that a pattern or a mirror can repeat, as in PropSpec::refType.
constexpr const char* kRepeatable = "extrude|revolve|hole|pattern|mirror|sweep|loft";

bool isMediaId(const std::string& s);  // a SHA-256 in hexadecimal

void checkHole(const Entity& e);
void checkPattern(const Entity& e);
void checkMirror(const Entity& e);
void checkSweep(const Entity& e);
void checkLoft(const Entity& e);
void checkDraft(const Entity& e);
void checkImported(const Entity& e);
void checkMesh(const Entity& e);
void checkInstance(const Entity& e);
void checkMate(const Entity& e);
// How they fit with others: a step repeats steps of its own body, a mate holds two instances of its
// own assembly together.
void checkFeatureLinks(const Entity& e, const std::function<const Entity*(EntityId)>& find);

}  // namespace aiocad::doc
