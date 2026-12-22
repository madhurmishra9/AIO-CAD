// SPDX-License-Identifier: GPL-3.0-or-later
// Exception-to-status translation shared by the C ABI translation units (ADR-002).
#pragma once

#include <cstdint>
#include <exception>
#include <new>
#include <string>

#include <Standard_Failure.hxx>

#include "aiocad_core.h"
#include "error.h"

namespace aiocad::capi {

// Message of the last failure on this thread (ac_last_error).
std::string& lastError();

inline int32_t fail(int32_t status, const std::string& msg) {
  lastError() = msg;
  return status;
}

inline int32_t toStatus(ErrorKind k) {
  switch (k) {
    case ErrorKind::InvalidArgument: return AC_ERR_INVALID_ARGUMENT;
    case ErrorKind::Geometry: return AC_ERR_GEOMETRY;
    case ErrorKind::Render: return AC_ERR_RENDER;
    case ErrorKind::Io: return AC_ERR_IO;
    case ErrorKind::NotFound: return AC_ERR_NOT_FOUND;
    case ErrorKind::State: return AC_ERR_STATE;
    case ErrorKind::Format: return AC_ERR_FORMAT;
    case ErrorKind::Cancelled: return AC_ERR_CANCELLED;
    case ErrorKind::Internal: break;
  }
  return AC_ERR_INTERNAL;
}

// Runs f and converts every exception into a status code plus ac_last_error() message.
template <typename F>
int32_t guarded(F&& f) {
  try {
    f();
    return AC_OK;
  } catch (const Error& e) {
    return fail(toStatus(e.kind()), e.what());
  } catch (const Standard_Failure& e) {
    return fail(AC_ERR_GEOMETRY, std::string("OCCT: ") + e.GetMessageString());
  } catch (const std::bad_alloc&) {
    return fail(AC_ERR_INTERNAL, "out of memory");
  } catch (const std::exception& e) {
    return fail(AC_ERR_INTERNAL, e.what());
  } catch (...) {
    return fail(AC_ERR_INTERNAL, "unknown error");
  }
}

// Copies s into a caller buffer per the header's string-out convention.
inline void copyOut(const std::string& s, char* buf, size_t capacity, size_t* out_len) {
  if (out_len) *out_len = s.size();
  if (buf && capacity > 0) {
    const size_t n = s.size() < capacity - 1 ? s.size() : capacity - 1;
    for (size_t i = 0; i < n; ++i) buf[i] = s[i];
    buf[n] = '\0';
  }
}

}  // namespace aiocad::capi
