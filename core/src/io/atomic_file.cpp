// SPDX-License-Identifier: GPL-3.0-or-later
#include "io/atomic_file.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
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

struct WriteResult {
  int err = 0;          // 0 or an errno
  bool opened = false;  // false: the file couldn't be opened or created
};

// Writes `bytes` to `file` and flushes it to disk. On an error the file is removed if
// `removeOnError`.
WriteResult writeNew(const std::string& file, const std::vector<uint8_t>& bytes, int flags, bool removeOnError) {
  const int fd = ::open(file.c_str(), O_WRONLY | O_CLOEXEC | flags, 0644);
  if (fd < 0) return {errno, false};
  int err = 0;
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
  } catch (int e) {
    err = e;
  }
  if (::close(fd) != 0 && err == 0) err = errno;
  if (err != 0 && removeOnError) ::unlink(file.c_str());
  return {err, true};
}

// Makes a rename into `path`'s folder durable.
void syncDir(const std::string& path) {
  const int dfd = ::open(parentDir(path).c_str(), O_RDONLY | O_CLOEXEC);
  if (dfd >= 0) {
    (void)::fsync(dfd);  // best effort: some file systems refuse fsync on directories
    ::close(dfd);
  }
}

std::string userTempDir() {
#if defined(__APPLE__)
  char buf[1024];
  const size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, buf, sizeof buf);
  if (n > 0 && n <= sizeof buf) return std::string(buf, n - 1);
#endif
  const char* t = std::getenv("TMPDIR");
  return t && *t ? std::string(t) : std::string("/tmp");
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
  const WriteResult w = writeNew(tmp, bytes, O_CREAT | O_TRUNC, true);
  if (!w.opened && (w.err == EACCES || w.err == EPERM)) {
    // No permission to create a file beside the target: the macOS sandbox grants the file the
    // user chose and nothing else in its folder. Write the copy in the user's temporary folder
    // and rename it over the target (the sandbox allows a rename onto a granted path), as
    // NSDocument does; if that is refused too, overwrite the file in place.
    std::string spare = userTempDir() + "/aiocad-save-XXXXXX";
    const int sfd = ::mkstemp(spare.data());
    if (sfd >= 0) {
      ::close(sfd);
      if (writeNew(spare, bytes, O_TRUNC, true).err == 0 && ::rename(spare.c_str(), path.c_str()) == 0) {
        syncDir(path);
        return;
      }
      ::unlink(spare.c_str());
    }
    const WriteResult inPlace = writeNew(path, bytes, O_CREAT | O_TRUNC, false);  // never remove the user's file
    if (inPlace.err != 0) ioError(inPlace.opened ? "Can't write" : "Can't create", path, std::strerror(inPlace.err));
    return;
  }
  if (w.err != 0) ioError(w.opened ? "Can't write" : "Can't create", tmp, std::strerror(w.err));
  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    const std::string reason = errnoText();
    ::unlink(tmp.c_str());
    ioError("Can't replace", path, reason);
  }
  syncDir(path);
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
