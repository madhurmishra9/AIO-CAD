// SPDX-License-Identifier: GPL-3.0-or-later
// Crash-safe file writes and bounded file reads. Paths are UTF-8 on every platform.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace aiocad::io {

// Replaces `path` with `bytes` so that after a crash or power loss the file holds either the old
// or the new content, never a mix: write "<path>.tmp", flush it to disk, rename it over `path`,
// then flush the directory (POSIX) / MoveFileEx with write-through (Windows).
// Throws Error(Io) with the OS message; the temporary file is removed on failure.
void writeFileAtomically(const std::string& path, const std::vector<uint8_t>& bytes);

// Reads a whole file. Throws Error(Io) if it can't be read, Error(Format) if it is larger than
// maxBytes.
std::vector<uint8_t> readFile(const std::string& path, size_t maxBytes);

}  // namespace aiocad::io
