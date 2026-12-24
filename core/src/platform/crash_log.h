// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace aiocad::platform {

/// From now on, a crash of this process adds a few lines to the file at `path` (UTF-8): what happened, and
/// where in which library. The system's own handling follows, so its crash reports stay as they are.
/// An empty path stops it.
void startCrashLog(const std::string& path);

}  // namespace aiocad::platform
