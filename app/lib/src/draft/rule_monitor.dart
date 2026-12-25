// SPDX-License-Identifier: GPL-3.0-or-later
// Keeps up with the state of the active document's constraints (degrees of freedom, what is
// free, glyph places) as it changes, and colours the drawing by it.
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';

import '../model/session.dart';

/// Colours of constrained geometry and of the state chip (0xAARRGGBB).
const freeColour = 0xFF2F6FED, fullColour = 0xFF1F9D55, conflictColour = 0xFFE0402A;

int _rgba(int argb) => ((argb & 0xFFFFFF) << 8) | 0xFF;

class RuleMonitor extends ChangeNotifier {
  RuleMonitor(this._session, {required this.viewport}) {
    _session.addListener(_check);
    _check();
  }

  final AiocadViewportController viewport;
  DocumentSession _session;
  DocumentSession get session => _session;
  set session(DocumentSession s) {
    if (s == _session) return;
    _session.removeListener(_check);
    _session = s..addListener(_check);
    _job?.cancel();
    _job = null;
    _revision = -1;
    _state = const RuleState();
    _tint();
    _check();
  }

  RuleState _state = const RuleState();

  /// The latest state; a little behind the document while it is being worked out.
  RuleState get state => _state;

  /// Whether there is anything to show.
  bool get active => _state.groups > 0;

  bool _shown = true;

  /// Glyphs and colours are shown.
  bool get shown => _shown;
  set shown(bool v) {
    if (v == _shown) return;
    _shown = v;
    _tint();
    notifyListeners();
  }

  int _revision = -1, _sketch = 0;
  AiocadJob<RuleState>? _job;
  bool _disposed = false;

  /// The sketch or floor, 0 for the drawing, or -1 on a sheet: nothing on it has constraints.
  int get _shownSketch => _session.sheet != 0 ? -1 : _session.space;

  void _check() {
    if (_disposed || _job != null || _session.document.isDisposed) return;
    final revision = _session.document.revision;
    final sketch = _shownSketch;
    if (revision == _revision && sketch == _sketch) return;
    // What is shown now has nothing to do with the state so far.
    if (sketch != _sketch) {
      _sketch = sketch;
      _show(const RuleState());
    }
    _revision = revision;
    if (sketch < 0) return;
    final AiocadJob<RuleState> job;
    try {
      job = _session.document.ruleState(sketch: sketch);
    } on AiocadCoreException {
      return;
    }
    _job = job;
    unawaited(
      job.result.then(
        (state) => _done(job, state),
        // Cancelled, or a document that can't be analysed: nothing is shown about it.
        onError: (Object _) => _done(job, const RuleState()),
      ),
    );
  }

  void _done(AiocadJob<RuleState> job, RuleState state) {
    if (_disposed || job != _job) return;
    _job = null;
    if (_shownSketch != _sketch) state = const RuleState(); // of what isn't shown any more
    _show(state);
    _check(); // it changed meanwhile
  }

  void _show(RuleState state) {
    bool nothing(RuleState s) => s.groups == 0 && s.glyphs.isEmpty;
    final quiet = nothing(state) && nothing(_state);
    _state = state;
    if (quiet) return;
    _tint();
    notifyListeners();
  }

  void _tint() => viewport.setTints({
    if (_shown) ...{
      for (final id in _state.free) id: _rgba(freeColour),
      for (final id in _state.full) id: _rgba(fullColour),
      for (final id in _state.conflict) id: _rgba(conflictColour),
    },
  });

  @override
  void dispose() {
    _disposed = true;
    _session.removeListener(_check);
    _job?.cancel();
    super.dispose();
  }
}
