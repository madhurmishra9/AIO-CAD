// SPDX-License-Identifier: GPL-3.0-or-later
// Field input with units, ft-in and variables (ADR-018), evaluated by the engine.
import 'dart:ffi';

import 'package:ffi/ffi.dart';

import 'core.dart';
import 'document.dart';

/// What a field holds: plain numbers typed into it take the field's unit.
enum ExprExpect { any, number, length, angle }

/// A value (mm, degrees or a plain number) and its dimension.
typedef ExprValue = ({double value, int lengthDim, int angleDim});

/// An expression that doesn't parse or has the wrong unit. [position] is the byte offset of the
/// offending token in the UTF-8 text, or -1.
final class ExpressionError implements Exception {
  const ExpressionError(this.message, this.position);
  final String message;
  final int position;
  @override
  String toString() => position >= 0 ? 'ExpressionError at $position: $message' : 'ExpressionError: $message';
}

extension Expressions on AiocadCore {
  /// Evaluates [text] as typed into a field. [document] (optional) gives the units for bare
  /// numbers and the variables. Throws [ExpressionError].
  ExprValue evaluate(String text, {AiocadDocument? document, ExprExpect expect = ExprExpect.any}) {
    return using((arena) {
      final t = text.toNativeUtf8(allocator: arena).cast<Char>();
      final value = arena<Double>();
      final l = arena<Int32>(), a = arena<Int32>(), pos = arena<Int32>();
      final status = raw.ac_expr_eval(
        document == null || document.isDisposed ? nullptr : document.handle,
        t,
        expect.index,
        value,
        l,
        a,
        pos,
      );
      if (status == AC_ERR_INVALID_ARGUMENT) throw ExpressionError(lastError, pos.value);
      check(status);
      return (value: value.value, lengthDim: l.value, angleDim: a.value);
    });
  }

  /// Whether [name] can name a variable (an identifier that isn't a unit, constant or function).
  bool isValidVariableName(String name) => using(
        (arena) => raw.ac_expr_valid_variable_name(name.toNativeUtf8(allocator: arena).cast()) != 0,
      );
}
