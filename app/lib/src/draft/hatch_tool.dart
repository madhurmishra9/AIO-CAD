// SPDX-License-Identifier: GPL-3.0-or-later
// The Hatch tool (M3): pick inside closed areas, or hatch selected closed shapes. Each hatch is
// one transaction.
import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'tools.dart';

/// Hatch (H): each pick inside a closed area fills it, with the shapes inside as islands, until
/// Enter. [Pattern] changes the fill; [Objects] hatches selected closed shapes instead. A
/// selection made before the tool starts is hatched at once.
class HatchTool extends DraftTool {
  HatchTool(super.host) {
    final sel = host.session.selection;
    if (sel.isNotEmpty) {
      _hatchObjects(sel);
      finish();
    }
  }

  /// The fill new hatches get: the last one chosen.
  static HatchFill fill = const HatchFill();

  bool _objects = false;

  /// Completes when the pattern dialog closes (tests await it).
  Future<void>? pending;

  @override
  DraftToolKind get kind => DraftToolKind.hatch;
  @override
  String get name => l.toolHatch;
  @override
  String get prompt => _objects ? l.promptHatchObjects : l.promptHatchPick(fill.solid ? l.hatchSolid : fill.pattern);
  @override
  List<ToolOption> get options =>
      _objects ? const [] : [ToolOption('Pattern', l.optionPattern), ToolOption('Objects', l.optionObjects)];
  @override
  Point2? get lastPoint => null;

  /// A pick inside an area is where the pointer is: snapping to an edge would put it on the
  /// boundary.
  @override
  bool get snaps => false;

  @override
  bool get selecting => _objects;

  double get _tolerance => host.pixelSize / 2;

  @override
  bool option(String text) {
    if (_objects) return false;
    if (ToolOption('Pattern', l.optionPattern).matches(text)) {
      pending = host.askHatchFill(fill).then((f) {
        if (f != null) fill = f;
      });
      return true;
    }
    if (ToolOption('Objects', l.optionObjects).matches(text)) {
      _objects = true;
      return true;
    }
    return false;
  }

  @override
  void point(Point2 p) {
    if (_objects) return;
    final id = host.session.edit(name, () => doc.hatchAt(p, fill, tolerance: _tolerance));
    // Nothing closed around the pick: the empty transaction records no undo step.
    if (id == 0) throw StateError(l.draftNoClosedArea);
  }

  @override
  void enter() {
    if (_objects) {
      final sel = host.session.selection;
      if (sel.isNotEmpty) _hatchObjects(sel);
    }
    finish();
  }

  void _hatchObjects(List<int> ids) {
    final id = host.session.edit(name, () => doc.hatchObjects(ids, fill, tolerance: _tolerance));
    host.session.selection = [id];
  }

  @override
  List<Preview> preview(Point2 cursor) => const [];
}
