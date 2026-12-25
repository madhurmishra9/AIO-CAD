// SPDX-License-Identifier: GPL-3.0-or-later
// Linked drawings (M6b): another file's drawing as one object that isn't edited here. It is read
// again on request.
import 'package:aiocad_viewport/aiocad_viewport.dart';

import 'tools.dart';

/// Another file, read. Whoever gets it disposes [document].
class LinkedFile {
  LinkedFile({required this.name, required this.path, required this.stamp, required this.document, this.partial = false});
  final String name;

  /// On phones only its name: apps aren't told where a file is.
  final String path;
  final String stamp;
  final AiocadDocument document;

  /// Something in it can't be shown here.
  final bool partial;
}

const _link = 'link:';

/// The path of the file that block [block] shows, or null if it isn't a linked drawing.
String? linkedPath(AiocadDocument doc, int block) {
  final source = doc.exists(block) ? doc.getString(block, 'source') : '';
  return source.startsWith(_link) ? source.substring(_link.length) : null;
}

enum LinkMode {
  /// A file to choose, then where it goes.
  place,

  /// Reads the selected one's file again.
  update,

  /// Another file for the selected one, or the same one from where it is now.
  replace,
}

class LinkTool extends DraftTool {
  LinkTool(super.host, this.mode) : _block = mode == LinkMode.place ? 0 : _selected(host) {
    // Once the controller listens.
    Future.microtask(() => runAsync(_read));
  }

  static int _selected(ToolHost host) {
    final doc = host.session.document;
    final sel = host.session.selection;
    if (sel.length == 1 && doc.entityType(sel.single) == 'insert') {
      final block = doc.getRef(sel.single, 'block').id;
      if (linkedPath(doc, block) != null) return block;
    }
    throw StateError(host.strings.linkSelect);
  }

  final LinkMode mode;
  final int _block;
  LinkedFile? _file;
  List<List<Point2>> _outlines = const [];

  Future<void> _read() async {
    final LinkedFile? file;
    try {
      file = await host.readLink(mode == LinkMode.update ? linkedPath(doc, _block) : null);
    } on Object {
      finish();
      rethrow;
    }
    if (file == null) return finish();
    if (done) return file.document.dispose();
    if (mode == LinkMode.place) {
      _file = file;
      final drawing = file.document.asDrawing();
      _outlines = blockOutlines(drawing, 0).take(3000).toList();
      drawing.dispose();
      return;
    }
    finish();
    try {
      if (!doc.exists(_block)) return;
      final same = mode == LinkMode.update && doc.getString(_block, 'stamp') == file.stamp;
      if (same) throw StateError(l.linkUpToDate);
      final read = file;
      host.session.edit(name, () => doc.link(_block, read.name, read.path, read.stamp, read.document));
      if (file.partial) throw StateError(l.linkPartial);
    } finally {
      file.document.dispose();
    }
  }

  @override
  DraftToolKind get kind => switch (mode) {
    LinkMode.place => DraftToolKind.link,
    LinkMode.update => DraftToolKind.linkUpdate,
    LinkMode.replace => DraftToolKind.linkReplace,
  };
  @override
  String get name => switch (mode) {
    LinkMode.place => l.toolLink,
    LinkMode.update => l.linkUpdate,
    LinkMode.replace => l.linkReplace,
  };
  @override
  String get prompt => _file == null ? l.promptLinkFile : l.promptLinkPlace;
  @override
  String? get info => _file?.partial ?? false ? l.linkPartial : null;
  @override
  Point2? get lastPoint => null;

  @override
  void point(Point2 p) {
    final file = _file;
    if (file == null) return;
    final id = host.session.edit(name, () {
      final block = doc.link(0, file.name, file.path, file.stamp, file.document);
      final id = newEntity('insert');
      doc
        ..setRef(id, 'block', EntityRef(block))
        ..setPoint(id, 'position', p);
      return id;
    });
    host.session.selection = [id];
    _end();
  }

  /// Where it is in its own file.
  @override
  void enter() => _file == null ? _end() : point(Point2.zero);

  @override
  void cancel() => _end();

  void _end() {
    _file?.document.dispose();
    _file = null;
    finish();
  }

  @override
  List<Preview> preview(Point2 cursor) => [
    for (final o in _outlines) PreviewPolyline([for (final p in o) p + cursor]),
  ];
}
