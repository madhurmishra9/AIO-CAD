// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:io';
import 'dart:typed_data';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../services/file_dialogs.dart';

/// A document's saved thumbnail (`thumb.png`, read without loading the document), or [icon]
/// while it loads, if the file has none, or when it can't be read.
class FileThumbnail extends StatefulWidget {
  const FileThumbnail({super.key, required this.core, required this.path, required this.icon, this.size = 56});

  final AiocadCore? core;
  final String path;
  final IconData icon;
  final double size;

  @override
  State<FileThumbnail> createState() => _FileThumbnailState();
}

class _FileThumbnailState extends State<FileThumbnail> {
  // Path -> (modification time, PNG); an empty PNG means "has none".
  static final Map<String, (DateTime, Uint8List)> _cache = {};

  Uint8List? _png;

  @override
  void initState() {
    super.initState();
    _load();
  }

  @override
  void didUpdateWidget(FileThumbnail old) {
    super.didUpdateWidget(old);
    if (old.path != widget.path) _load();
  }

  void _load() {
    _png = null;
    final core = widget.core;
    if (core == null || isDrawingName(widget.path)) return;
    final DateTime modified;
    try {
      final stat = File(widget.path).statSync();
      if (stat.type == FileSystemEntityType.notFound) return;
      modified = stat.modified;
    } on FileSystemException {
      return;
    }
    final cached = _cache[widget.path];
    if (cached != null && cached.$1 == modified) {
      _png = cached.$2;
      return;
    }
    final path = widget.path;
    unawaited(
      AiocadDocument.readThumbnail(core, path).result.then(
        (png) {
          _cache[path] = (modified, png);
          if (mounted && widget.path == path) setState(() => _png = png);
        },
        onError: (Object _) {}, // an unreadable or old file keeps the icon
      ),
    );
  }

  @override
  Widget build(BuildContext context) {
    final png = _png;
    final theme = Theme.of(context);
    if (png == null || png.isEmpty) {
      return SizedBox.square(dimension: widget.size, child: Icon(widget.icon));
    }
    return ClipRRect(
      borderRadius: BorderRadius.circular(6),
      child: DecoratedBox(
        decoration: BoxDecoration(border: Border.all(color: theme.colorScheme.outlineVariant)),
        child: Image.memory(
          png,
          width: widget.size,
          height: widget.size,
          fit: BoxFit.cover,
          filterQuality: FilterQuality.medium,
          gaplessPlayback: true,
          excludeFromSemantics: true,
        ),
      ),
    );
  }
}
