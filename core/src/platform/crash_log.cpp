// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform/crash_log.h"

#include <cstdint>
#include <cstring>

#include "error.h"

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#else
#  include <dlfcn.h>
#  include <fcntl.h>
#  include <signal.h>
#  include <unistd.h>
#  if defined(__ANDROID__)
#    include <unwind.h>
#  else
#    include <execinfo.h>
#  endif
#endif

// In a crashed process little can be relied on: no memory is allocated and no lock is taken here. The path
// waits in a fixed array, and text is put together by hand.
namespace aiocad::platform {
namespace {

constexpr int kFrames = 48;

/// Collects a line and writes it.
struct Line {
  char text[512];
  size_t n = 0;

  Line& add(const char* s) {
    while (s && *s && n < sizeof text - 1) text[n++] = *s++;
    return *this;
  }
  Line& hex(uintptr_t v) {
    char digits[2 * sizeof v];
    int k = 0;
    do digits[k++] = "0123456789abcdef"[v & 15];
    while ((v >>= 4) != 0);
    add("0x");
    while (k > 0 && n < sizeof text - 1) text[n++] = digits[--k];
    return *this;
  }
};

#if defined(_WIN32)

wchar_t gPath[1024];
LPTOP_LEVEL_EXCEPTION_FILTER gBefore = nullptr;
bool gOn = false;

void write(HANDLE file, Line& line) {
  line.add("\n");
  DWORD done = 0;
  WriteFile(file, line.text, static_cast<DWORD>(line.n), &done, nullptr);
  line.n = 0;
}

void frame(HANDLE file, Line& line, void* at) {
  HMODULE module = nullptr;
  char name[MAX_PATH] = "";
  if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                         static_cast<const char*>(at), &module)) {
    GetModuleFileNameA(module, name, MAX_PATH);
  }
  const char* base = std::strrchr(name, '\\');
  line.add("  ").add(base ? base + 1 : name).add(" + ");
  write(file, line.hex(reinterpret_cast<uintptr_t>(at) - reinterpret_cast<uintptr_t>(module)));
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* e) {
  static volatile LONG once = 0;
  if (gOn && InterlockedExchange(&once, 1) == 0) {
    HANDLE file = CreateFileW(gPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
      Line line;
      write(file, line.add("CRASH exception ").hex(e->ExceptionRecord->ExceptionCode));
      frame(file, line, e->ExceptionRecord->ExceptionAddress);
      void* at[kFrames];
      const int n = CaptureStackBackTrace(0, kFrames, at, nullptr);
      for (int i = 0; i < n; ++i) frame(file, line, at[i]);
      CloseHandle(file);
    }
  }
  return gBefore ? gBefore(e) : EXCEPTION_CONTINUE_SEARCH;
}

#else

constexpr int kSignals[] = {
    SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL,
#if defined(__aarch64__)
    SIGTRAP,  // what a failed check of the compiler's raises there
#endif
};

char gPath[1024];
struct sigaction gBefore[sizeof kSignals / sizeof *kSignals];
bool gOn = false;

const char* nameOf(int signal) {
  switch (signal) {
    case SIGSEGV: return "SIGSEGV (memory that isn't there)";
    case SIGABRT: return "SIGABRT (gave up)";
    case SIGBUS: return "SIGBUS (memory that can't be read)";
    case SIGFPE: return "SIGFPE (arithmetic)";
    case SIGILL: return "SIGILL (not an instruction)";
    default: return "SIGTRAP (trap)";
  }
}

void write(int file, Line& line) {
  line.add("\n");
  for (size_t at = 0; at < line.n;) {
    const ssize_t n = ::write(file, line.text + at, line.n - at);
    if (n <= 0) break;
    at += static_cast<size_t>(n);
  }
  line.n = 0;
}

void frame(int file, uintptr_t at) {
  Line line;
  Dl_info info{};
  if (dladdr(reinterpret_cast<void*>(at), &info) && info.dli_fname) {
    const char* base = std::strrchr(info.dli_fname, '/');
    line.add("  ").add(base ? base + 1 : info.dli_fname).add(" + ");
    line.hex(at - reinterpret_cast<uintptr_t>(info.dli_fbase));
    if (info.dli_sname) line.add(" ").add(info.dli_sname);
  } else {
    line.add("  ").hex(at);
  }
  write(file, line);
}

struct Stack {
  void* at[kFrames];
  int n = 0;
};

#if defined(__ANDROID__)
// Bionic has backtrace() only from Android 13.
_Unwind_Reason_Code onFrame(_Unwind_Context* context, void* data) {
  auto& stack = *static_cast<Stack*>(data);
  const uintptr_t at = _Unwind_GetIP(context);
  if (at == 0 || stack.n >= kFrames) return _URC_END_OF_STACK;
  stack.at[stack.n++] = reinterpret_cast<void*>(at);
  return _URC_NO_REASON;
}
void walk(Stack& stack) { _Unwind_Backtrace(onFrame, &stack); }
#else
// The C library's own. On Linux the process has two unwinders, libgcc's and one that Flutter's library exports:
// _Unwind_Backtrace and _Unwind_GetIP can come from different ones, and that crashes.
void walk(Stack& stack) { stack.n = ::backtrace(stack.at, kFrames); }
#endif

void onCrash(int signal, siginfo_t* info, void*) {
  // Whatever goes wrong from here on is for the system: its handling comes back first.
  for (size_t i = 0; i < sizeof kSignals / sizeof *kSignals; ++i) sigaction(kSignals[i], &gBefore[i], nullptr);
  const int file = ::open(gPath, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
  if (file >= 0) {
    Line line;
    line.add("CRASH ").add(nameOf(signal));
    if (signal == SIGSEGV || signal == SIGBUS) line.add(" at ").hex(reinterpret_cast<uintptr_t>(info->si_addr));
    write(file, line);  // before the walk, which may not work
    Stack stack;
    walk(stack);
    for (int i = 0; i < stack.n; ++i) frame(file, reinterpret_cast<uintptr_t>(stack.at[i]));
    ::close(file);
  }
  // A fault happens again on return, with the system's handling. What was sent has to be sent again.
  if (info->si_code <= 0) ::raise(signal);
}

#endif

}  // namespace

void startCrashLog(const std::string& path) {
#if defined(_WIN32)
  if (path.empty()) {
    if (gOn) SetUnhandledExceptionFilter(gBefore);
    gOn = false;
    return;
  }
  if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.c_str(), -1, gPath, 1024)) {
    throw Error(ErrorKind::InvalidArgument, "the path of the crash log is too long");
  }
  if (!gOn) gBefore = SetUnhandledExceptionFilter(onCrash);
  gOn = true;
#else
  constexpr size_t n = sizeof kSignals / sizeof *kSignals;
  if (path.empty()) {
    for (size_t i = 0; gOn && i < n; ++i) sigaction(kSignals[i], &gBefore[i], nullptr);
    gOn = false;
    return;
  }
  if (path.size() >= sizeof gPath) throw Error(ErrorKind::InvalidArgument, "the path of the crash log is too long");
  std::memcpy(gPath, path.c_str(), path.size() + 1);
  if (gOn) return;
  // The walk's first use may allocate, which a crashed process can't: so it is used once now.
  Stack warm;
  walk(warm);
  struct sigaction action{};
  action.sa_sigaction = onCrash;
  action.sa_flags = SA_SIGINFO | SA_ONSTACK;  // on the stack for signals where a thread has one
  sigemptyset(&action.sa_mask);
  for (size_t i = 0; i < n; ++i) sigaction(kSignals[i], &action, &gBefore[i]);
  gOn = true;
#endif
}

}  // namespace aiocad::platform
