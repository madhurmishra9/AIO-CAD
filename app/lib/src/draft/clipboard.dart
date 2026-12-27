// SPDX-License-Identifier: GPL-3.0-or-later
// Copy and paste (version 1.1, ADR-028). The clipboard is the app's own: it holds a small document, and
// works between the drawings that are open, and after another one was opened.
import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'tools.dart';

/// Hangs what was copied on the pointer by its lower left corner, until a point places it.
class PasteTool extends DraftTool {
  PasteTool(super.host, this.clip) {
    final outline = clip.outline();
    if (outline != null) _ghost = Ghost(outline);
  }

  final AiocadDocument clip;
  Ghost? _ghost;

  @override
  DraftToolKind get kind => DraftToolKind.paste;
  @override
  String get name => l.toolPaste;
  @override
  String get prompt => l.promptPaste;
  @override
  List<ToolOption> get options => [ToolOption('Original', l.optionOriginalPlace)];
  @override
  Point2? get lastPoint => null;

  @override
  void point(Point2 p) => _paste(p - (_ghost?.min ?? Point2.zero));

  @override
  bool option(String text) {
    if (!options.single.matches(text)) return false;
    _paste(Point2.zero);
    return true;
  }

  @override
  void enter() => finish();

  void _paste(Point2 by) {
    finish();
    final s = host.session;
    final pasted = s.edit(name, () => doc.paste(clip, space: s.space, by: by));
    s.selection = pasted.objects;
    if (pasted.left > 0) throw StateError(l.pasteLeft(pasted.left)); // it says so, though the others are there
  }

  @override
  List<Preview> preview(Point2 cursor) {
    final g = _ghost;
    return g == null ? const [] : g.at([Affine2.translate(cursor - g.min)]);
  }
}
