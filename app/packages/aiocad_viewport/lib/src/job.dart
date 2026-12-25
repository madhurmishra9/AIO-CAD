// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:ffi';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';
import 'core.dart';

/// A long engine operation running on the core's worker pool (ADR-009).
///
/// [result] completes with the value, or with an [AiocadCoreException] (status
/// `AC_ERR_CANCELLED` after [cancel]). [progress] can be polled at any time; the UI shows a
/// progress/cancel indicator for jobs that take longer than ~300 ms.
class AiocadJob<T> {
  AiocadJob._(this._core, this._take);

  /// Starts a job. [start] calls an `ac_job_*` function with the completion callback and the
  /// out-pointer; [take] extracts the value from the finished job (on the isolate's thread).
  static AiocadJob<T> start<T>(
    AiocadCore core,
    int Function(ac_job_callback callback, Pointer<Pointer<ac_job>> out) start,
    T Function(AiocadCore core, Pointer<ac_job> job) take,
  ) {
    final job = AiocadJob<T>._(core, take);
    // A listener callable may be called from any thread; it posts to this isolate.
    final callable = NativeCallable<ac_job_callbackFunction>.listener(job._onDone);
    job._callable = callable;
    final out = calloc<Pointer<ac_job>>();
    try {
      final status = start(callable.nativeFunction, out);
      if (status != AC_OK) {
        callable.close();
        throw AiocadCoreException(status, core.lastError);
      }
      job._job = out.value;
    } finally {
      calloc.free(out);
    }
    return job;
  }

  final AiocadCore _core;
  final T Function(AiocadCore core, Pointer<ac_job> job) _take;
  final Completer<T> _completer = Completer<T>();
  NativeCallable<ac_job_callbackFunction>? _callable;
  Pointer<ac_job> _job = nullptr;
  bool _cancelled = false;

  Future<T> get result => _completer.future;
  bool get isFinished => _completer.isCompleted;

  /// Fraction done, 0..1.
  double get progress => _job == nullptr ? 1.0 : _core.raw.ac_job_progress(_job);

  /// Asks the job to stop. It may still complete normally if it was past the point of no
  /// return (a save that is already writing).
  void cancel() {
    _cancelled = true;
    if (_job != nullptr) _core.raw.ac_job_cancel(_job);
  }

  bool get cancelRequested => _cancelled;

  void _onDone(Pointer<Void> user, int status) {
    // Runs on this isolate after the job finished (so _job is set: the start call returned).
    _callable?.close();
    _callable = null;
    final job = _job;
    try {
      if (status == AC_OK) {
        _completer.complete(_take(_core, job));
      } else {
        final message = _core.readString((buf, cap, len) => _core.raw.ac_job_error(job, buf, cap, len));
        _completer.completeError(AiocadCoreException(status, message));
      }
    } catch (e, st) {
      _completer.completeError(e, st);
    } finally {
      _core.raw.ac_job_destroy(job);
      _job = nullptr;
    }
  }
}

/// The bytes a finished job made; empty if there are none.
Uint8List takeBytes(AiocadCore core, Pointer<ac_job> job) => takeBytesAndToken(core, job).bytes;

({Uint8List bytes, int token}) takeBytesAndToken(AiocadCore core, Pointer<ac_job> job) => using((arena) {
      final bytes = arena<Pointer<ac_bytes>>();
      final token = arena<Uint64>();
      core.check(core.raw.ac_job_take_bytes(job, bytes, token));
      try {
        final size = core.raw.ac_bytes_size(bytes.value);
        final data = size == 0 ? Uint8List(0) : Uint8List.fromList(core.raw.ac_bytes_data(bytes.value).asTypedList(size));
        return (bytes: data, token: token.value);
      } finally {
        core.raw.ac_bytes_destroy(bytes.value);
      }
    });
