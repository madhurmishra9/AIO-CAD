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
    case ErrorKind::Conflict: return AC_ERR_CONFLICT;
    case ErrorKind::Redundant: return AC_ERR_REDUNDANT;
    case ErrorKind::Internal: break;
  }
  return AC_ERR_INTERNAL;
}

// Status and message for an exception, without touching ac_last_error().
inline int32_t statusOf(std::exception_ptr e, std::string& message) {
  if (!e) {
    message.clear();
    return AC_OK;
  }
  try {
    std::rethrow_exception(e);
  } catch (const Error& err) {
    message = err.what();
    return toStatus(err.kind());
  } catch (const Standard_Failure& err) {
    message = std::string("OCCT: ") + err.GetMessageString();
    return AC_ERR_GEOMETRY;
  } catch (const std::bad_alloc&) {
    message = "out of memory";
  } catch (const std::exception& err) {
    message = err.what();
  } catch (...) {
    message = "unknown error";
  }
  return AC_ERR_INTERNAL;
}

// Runs f and converts every exception into a status code plus ac_last_error() message.
template <typename F>
int32_t guarded(F&& f) {
  try {
    f();
    return AC_OK;
  } catch (...) {
    std::string message;
    const int32_t status = statusOf(std::current_exception(), message);
    return fail(status, message);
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
