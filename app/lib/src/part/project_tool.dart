// SPDX-License-Identifier: GPL-3.0-or-later
// Takes edges of the part into the sketch being drawn on. They follow the part when it changes.
import 'package:aiocad_viewport/aiocad_viewport.dart';

import '../draft/tools.dart';

class ProjectTool extends DraftTool {
  ProjectTool(super.host);

  @override
  DraftToolKind get kind => DraftToolKind.project;
  @override
  String get name => l.toolProject;
  @override
  String get prompt => l.promptProject;
  @override
  Point2? get lastPoint => null;
  @override
  bool get picksShape => true;
  @override
  void point(Point2 p) => throw StateError(l.promptProject);
  @override
  void value(double v, Point2 cursor) => throw StateError(l.promptProject);

  /// One undo step for each pick; the tool stays for the next.
  @override
  void pickShape(ShapeRef shape) {
    final made = host.session.edit(name, () => doc.project(host.session.sketch, [shape]));
    if (made.isEmpty) throw StateError(l.projectNothingNew);
  }

  @override
  List<Preview> preview(Point2 cursor) => const [];
}
