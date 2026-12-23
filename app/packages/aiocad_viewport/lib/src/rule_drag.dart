// SPDX-License-Identifier: GPL-3.0-or-later
// Dragging geometry that has constraints (M4, ADR-020).
import 'dart:async';
import 'dart:ffi';

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';
import 'core.dart';
import 'document.dart';

/// A drag of one grip of a constrained entity. The engine solves each place of the pointer on a
/// thread of its own, skipping the ones that newer ones overtake, and [onSolved] is called when
/// there is something new to show. The document changes only with [apply].
class RuleDrag {
  /// [grip]: a point as in [Anchor.part], where `mid` of a line and `centre` of a curve move all
  /// of it; or `radius` of a circle or arc. Curves in [outline] are drawn to [tolerance] (mm).
  RuleDrag(this._doc, int id, String grip, {required double tolerance, this.onSolved}) {
    final callable = NativeCallable<ac_drag_callbackFunction>.listener(_solved);
    using((arena) {
      final out = arena<Pointer<ac_drag>>();
      final part = grip.toNativeUtf8(allocator: arena).cast<Char>();
      final status = _core.raw.ac_drag_begin(_doc.handle, id, part, tolerance, callable.nativeFunction, nullptr, out);
      if (status != AC_OK) {
        callable.close();
        _core.check(status);
      }
      _drag = out.value;
    });
    _callable = callable;
  }

  final AiocadDocument _doc;
  AiocadCore get _core => _doc.core;
  late final NativeCallable<ac_drag_callbackFunction> _callable;
  Pointer<ac_drag> _drag = nullptr;
  int _asked = 0, _have = 0;
  Completer<void>? _settling;

  /// Called on this isolate when a place was solved.
  void Function()? onSolved;

  /// What moved, as solved last.
  List<List<Point2>> outline = const [];

  /// Why this can't be dragged, once that is known.
  AiocadCoreException? error;

  void move(Point2 to) {
    if (_drag == nullptr) return;
    using((arena) {
      final seq = arena<Uint64>();
      _core.check(_core.raw.ac_drag_move(_drag, to.x, to.y, seq));
      _asked = seq.value;
    });
  }

  /// Completes when the last [move] was solved, or the drag ended.
  Future<void> get settled {
    if (_have >= _asked || _drag == nullptr) return Future.value();
    return (_settling ??= Completer<void>()).future;
  }

  /// Writes the result solved last into the document's open transaction; returns how many
  /// entities it changes. Throws if the document has changed since the drag began.
  int apply() => using((arena) {
        final n = arena<Size>();
        _core.check(_drag == nullptr ? AC_ERR_STATE : _core.raw.ac_drag_apply(_drag, n));
        return n.value;
      });

  void _solved(Pointer<Void> _, int seq) {
    if (_drag == nullptr) return;
    _have = seq;
    final status = _core.raw.ac_drag_status(_drag);
    error = status == AC_OK ? null : AiocadCoreException(status, _core.lastError);
    outline = _readOutline();
    onSolved?.call();
    if (_have >= _asked) {
      _settling?.complete();
      _settling = null;
    }
  }

  List<List<Point2>> _readOutline() => using((arena) {
        final n = arena<Size>();
        _core.check(_core.raw.ac_drag_outline(_drag, nullptr, 0, n));
        final capacity = n.value;
        if (capacity == 0) return const [];
        final xy = arena<Double>(capacity);
        _core.check(_core.raw.ac_drag_outline(_drag, xy, capacity, n));
        final out = <List<Point2>>[];
        var line = <Point2>[];
        // The worker may have solved another place in between: read what fits.
        for (var i = 0; i + 1 < n.value && i + 1 < capacity; i += 2) {
          if (xy[i].isNaN) {
            out.add(line);
            line = [];
          } else {
            line.add(Point2(xy[i], xy[i + 1]));
          }
        }
        return out;
      });

  void dispose() {
    if (_drag == nullptr) return;
    _core.raw.ac_drag_end(_drag);
    _drag = nullptr;
    _callable.close();
    onSolved = null;
    _settling?.complete();
    _settling = null;
  }
}
