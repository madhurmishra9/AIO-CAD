// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/atomic_file.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "error.h"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace aiocad::io {

namespace {

[[noreturn]] void ioError(const std::string& what, const std::string& path, const std::string& reason) {
  throw Error(ErrorKind::Io, what + " '" + path + "': " + reason);
}

#if defined(_WIN32)

std::wstring wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0);
  if (n <= 0) throw Error(ErrorKind::InvalidArgument, "path is not valid UTF-8");
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), w.data(), n);
  return w;
}

std::string lastErrorText() {
  const DWORD code = GetLastError();
  char buf[512] = {0};
  FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0, buf, sizeof buf,
                 nullptr);
  std::string s(buf);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
  return s.empty() ? "error " + std::to_string(code) : s;
}

#else

std::string errnoText() { return std::strerror(errno); }

std::string parentDir(const std::string& path) {
  const auto slash = path.find_last_of('/');
  if (slash == std::string::npos) return ".";
  if (slash == 0) return "/";
  return path.substr(0, slash);
}

void flushFd(int fd) {
#if defined(__APPLE__)
  // fsync on Apple platforms doesn't flush the drive's cache; F_FULLFSYNC does.
  if (fcntl(fd, F_FULLFSYNC) == 0) return;
#endif
  if (fsync(fd) != 0) throw errno;
}

#endif

}  // namespace

void writeFileAtomically(const std::string& path, const std::vector<uint8_t>& bytes) {
  if (path.empty()) throw Error(ErrorKind::InvalidArgument, "empty path");
  const std::string tmp = path + ".tmp";
#if defined(_WIN32)
  const std::wstring wtmp = wide(tmp), wpath = wide(path);
  HANDLE h = CreateFileW(wtmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) ioError("Can't create", tmp, lastErrorText());
  size_t done = 0;
  bool ok = true;
  std::string reason;
  while (ok && done < bytes.size()) {
    const DWORD chunk = DWORD(std::min<size_t>(bytes.size() - done, 1u << 30));
    DWORD written = 0;
    if (!WriteFile(h, bytes.data() + done, chunk, &written, nullptr) || written == 0) {
      ok = false;
      reason = lastErrorText();
    }
    done += written;
  }
  if (ok && !FlushFileBuffers(h)) {
    ok = false;
    reason = lastErrorText();
  }
  CloseHandle(h);
  if (!ok) {
    DeleteFileW(wtmp.c_str());
    ioError("Can't write", tmp, reason);
  }
  if (!MoveFileExW(wtmp.c_str(), wpath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    reason = lastErrorText();
    DeleteFileW(wtmp.c_str());
    ioError("Can't replace", path, reason);
  }
#else
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  if (fd < 0) ioError("Can't create", tmp, errnoText());
  try {
    size_t done = 0;
    while (done < bytes.size()) {
      const ssize_t n = ::write(fd, bytes.data() + done, bytes.size() - done);
      if (n < 0) {
        if (errno == EINTR) continue;
        throw errno;
      }
      done += size_t(n);
    }
    flushFd(fd);
  } catch (int err) {
    ::close(fd);
    ::unlink(tmp.c_str());
    ioError("Can't write", tmp, std::strerror(err));
  }
  if (::close(fd) != 0) {
    const std::string reason = errnoText();
    ::unlink(tmp.c_str());
    ioError("Can't write", tmp, reason);
  }
  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    const std::string reason = errnoText();
    ::unlink(tmp.c_str());
    ioError("Can't replace", path, reason);
  }
  // Make the rename itself durable.
  const int dfd = ::open(parentDir(path).c_str(), O_RDONLY | O_CLOEXEC);
  if (dfd >= 0) {
    (void)::fsync(dfd);  // best effort: some file systems refuse fsync on directories
    ::close(dfd);
  }
#endif
}

std::vector<uint8_t> readFile(const std::string& path, size_t maxBytes) {
#if defined(_WIN32)
  HANDLE h = CreateFileW(wide(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) ioError("Can't open", path, lastErrorText());
  LARGE_INTEGER size{};
  if (!GetFileSizeEx(h, &size)) {
    const std::string reason = lastErrorText();
    CloseHandle(h);
    ioError("Can't read", path, reason);
  }
  if (uint64_t(size.QuadPart) > maxBytes) {
    CloseHandle(h);
    throw Error(ErrorKind::Format, "'" + path + "' is too large (" + std::to_string(size.QuadPart) + " bytes)");
  }
  std::vector<uint8_t> out(size_t(size.QuadPart));
  size_t done = 0;
  while (done < out.size()) {
    DWORD got = 0;
    const DWORD chunk = DWORD(std::min<size_t>(out.size() - done, 1u << 30));
    if (!ReadFile(h, out.data() + done, chunk, &got, nullptr) || got == 0) {
      const std::string reason = lastErrorText();
      CloseHandle(h);
      ioError("Can't read", path, reason);
    }
    done += got;
  }
  CloseHandle(h);
  return out;
#else
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) ioError("Can't open", path, errnoText());
  struct stat st {};
  if (fstat(fd, &st) != 0) {
    const std::string reason = errnoText();
    ::close(fd);
    ioError("Can't read", path, reason);
  }
  if (!S_ISREG(st.st_mode)) {
    ::close(fd);
    ioError("Can't read", path, "not a regular file");
  }
  if (uint64_t(st.st_size) > maxBytes) {
    ::close(fd);
    throw Error(ErrorKind::Format, "'" + path + "' is too large (" + std::to_string(st.st_size) + " bytes)");
  }
  std::vector<uint8_t> out(size_t(st.st_size));
  size_t done = 0;
  while (done < out.size()) {
    const ssize_t n = ::read(fd, out.data() + done, out.size() - done);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) {
      const std::string reason = n < 0 ? errnoText() : "file shrank while reading";
      ::close(fd);
      ioError("Can't read", path, reason);
    }
    done += size_t(n);
  }
  ::close(fd);
  return out;
#endif
}

}  // namespace aiocad::io
