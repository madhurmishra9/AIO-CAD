// SPDX-License-Identifier: GPL-3.0-or-later
// Draft-mode input: cursor, snaps, tracking, typed commands and coordinates, and the active
// tool. Widgets feed it pointer positions and text; it drives the tools.
import 'dart:ui' show Offset;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';

import 'coords.dart';
import 'tools.dart';

/// Command-line aliases (as AutoCAD's defaults).
const toolAliases = {
  'l': DraftToolKind.line,
  'line': DraftToolKind.line,
  'pl': DraftToolKind.polyline,
  'pline': DraftToolKind.polyline,
  'polyline': DraftToolKind.polyline,
  'c': DraftToolKind.circle,
  'circle': DraftToolKind.circle,
  'a': DraftToolKind.arc,
  'arc': DraftToolKind.arc,
  'rec': DraftToolKind.rectangle,
  'rectang': DraftToolKind.rectangle,
  'rectangle': DraftToolKind.rectangle,
  'po': DraftToolKind.point,
  'point': DraftToolKind.point,
  't': DraftToolKind.text,
  'dt': DraftToolKind.text,
  'text': DraftToolKind.text,
};

class DraftController extends ChangeNotifier {
  DraftController({required this.host, required this.viewport, required this.evaluate});

  final ToolHost host;
  final AiocadViewportController viewport;
  final Evaluate evaluate;

  DraftTool? _tool;
  DraftTool? get tool => _tool;

  /// The raw cursor (world mm) and the point a click would place there.
  Point2 cursor = const Point2(0, 0);
  Snap? snap;
  Point2 get effective => snap?.kind != null ? snap!.point : _tracked ?? cursor;
  Point2? _tracked;

  bool osnap = true;
  bool ortho = false;
  bool polar = false;
  bool gridSnap = false;
  Set<SnapKind> snapKinds = SnapKind.defaults;
  double polarStepDeg = 15;

  /// Snap aperture (logical pixels): larger for touch.
  double aperture = 12;

  /// The last error or hint, for the prompt line; cleared by the next input.
  String? message;

  /// Bumped when a typed point lands, so the overlay can flash it (tests read it too).
  int placed = 0;

  // ------------------------------------------------------------------ tools

  void start(DraftToolKind kind) {
    _tool?.cancel();
    _tool = makeTool(kind, host);
    message = null;
    notifyListeners();
  }

  /// Ends the tool after Enter, Esc or completion.
  void _settle() {
    if (_tool?.done ?? false) _tool = null;
    notifyListeners();
  }

  void enter() {
    final t = _tool;
    if (t == null) return;
    _guard(t.enter);
    _settle();
  }

  void escape() {
    final t = _tool;
    if (t == null) return;
    t.cancel();
    _tool = null;
    message = null;
    notifyListeners();
  }

  // ------------------------------------------------------------------ cursor

  /// The pointer moved to `screen` (logical pixels in the viewport).
  void hover(Offset screen) {
    cursor = viewport.view2d.value.screenToWorld(screen);
    _update();
  }

  /// The cursor moved to `world` (mm): typed input and tests.
  void aim(Point2 world) {
    cursor = world;
    _update();
  }

  void _update() {
    final from = _tool?.lastPoint;
    final kinds = {if (osnap) ...snapKinds, if (gridSnap) SnapKind.grid};
    snap = kinds.isEmpty
        ? null
        : viewport.snap(cursor, aperture: aperture, kinds: kinds, from: from, gridMm: viewport.view2d.value.gridMinor);
    if (snap?.kind == null) snap = null;
    _tracked = null;
    if (from != null && snap == null) {
      if (ortho) {
        _tracked = trackPolar(from, cursor, 90);
      } else if (polar) {
        // Within 3 logical pixels' worth of angle of a step, at the cursor's distance.
        _tracked = trackPolar(from, cursor, polarStepDeg, withinDeg: 2);
        if (_tracked == cursor) _tracked = null;
      }
    }
    notifyListeners();
  }

  /// A click or a lifted finger at `screen`: the tool takes the effective point.
  void click(Offset screen) {
    hover(screen);
    final t = _tool;
    if (t == null) return;
    final p = effective;
    _guard(() => t.point(p));
    _settle();
    _update();
  }

  // ------------------------------------------------------------------ typing

  /// A line typed into the command bar. Returns false if it wasn't understood (the bar keeps
  /// the text so it can be corrected).
  bool submit(String text) {
    final t = text.trim();
    message = null;
    if (t.isEmpty) {
      // Enter on an empty bar ends the tool; with none, it would repeat the last command.
      enter();
      return true;
    }
    final lower = t.toLowerCase();
    final tool = _tool;
    PointInput? input;
    if (tool != null && !_guard(() => input = parsePointInput(t, evaluate))) {
      notifyListeners();
      return false;
    }
    // Tool options first ("C" closes a line rather than starting a circle).
    if (tool != null && RegExp(r'^[A-Za-z]+$').hasMatch(t)) {
      var handled = false;
      if (_guard(() => handled = tool.option(t)) && handled) {
        _settle();
        _update();
        return true;
      }
    }
    final alias = toolAliases[lower];
    if (alias != null) {
      start(alias);
      return true;
    }
    if ((lower == 'u' || lower == 'undo') && tool == null) {
      host.session.undo();
      notifyListeners();
      return true;
    }
    if (tool == null || (input == null && RegExp(r'^[A-Za-z]+$').hasMatch(t) && !_isVariable(t))) {
      message = host.strings.draftUnknownCommand(t);
      notifyListeners();
      return false;
    }
    final last = tool.lastPoint;
    final ok = _guard(() {
      switch (input) {
        case AbsolutePoint(:final point):
          tool.point(point);
        case RelativePoint(:final delta):
          tool.point((last ?? const Point2(0, 0)) + delta);
        case DistanceInput(:final distance):
          // Direct distance along the tracked direction when tracking holds it.
          tool.value(distance, effective);
        case null:
          // A word: neither option nor alias; maybe a variable, as a distance.
          tool.value(evaluate(t, ExprExpect.length), effective);
      }
    });
    if (ok) ++placed;
    _settle();
    _update();
    return ok;
  }

  bool _isVariable(String name) {
    try {
      evaluate(name, ExprExpect.length);
      return true;
    } on Object {
      return false;
    }
  }

  /// Runs `f`, turning tool and expression errors into the prompt-line message.
  bool _guard(void Function() f) {
    try {
      f();
      return true;
    } on ExpressionError catch (e) {
      message = e.message;
    } on StateError catch (e) {
      message = e.message;
    } on AiocadCoreException catch (e) {
      message = e.message;
    }
    return false;
  }

  void toggle({bool? osnap, bool? ortho, bool? polar, bool? gridSnap}) {
    if (osnap != null) this.osnap = osnap;
    if (ortho != null) {
      this.ortho = ortho;
      if (ortho) this.polar = false;
    }
    if (polar != null) {
      this.polar = polar;
      if (polar) this.ortho = false;
    }
    if (gridSnap != null) this.gridSnap = gridSnap;
    _update();
  }

  @override
  void dispose() {
    _tool?.cancel();
    super.dispose();
  }
}
