// SPDX-License-Identifier: GPL-3.0-or-later
// The library sheet (M3): furniture or symbols grouped by room, with a search, and the
// document's own blocks. Thumbnails are drawn from the items' shapes.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import 'furnish_tools.dart';
import 'library.dart';

Future<LibraryPick?> showLibrarySheet(
  BuildContext context,
  DocumentSession session,
  Library library, {
  required bool symbols,
}) => showModalBottomSheet<LibraryPick>(
  context: context,
  isScrollControlled: true,
  showDragHandle: true,
  builder: (context) => FractionallySizedBox(
    heightFactor: 0.75,
    child: _LibrarySheet(session: session, library: library, symbols: symbols),
  ),
);

class _LibrarySheet extends StatefulWidget {
  const _LibrarySheet({required this.session, required this.library, required this.symbols});

  final DocumentSession session;
  final Library library;
  final bool symbols;

  @override
  State<_LibrarySheet> createState() => _LibrarySheetState();
}

class _LibrarySheetState extends State<_LibrarySheet> {
  String _query = '';

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final doc = widget.session.document;
    final items = [
      for (final i in widget.library.items)
        if (i.isSymbol == widget.symbols && i.matches(_query)) i,
    ];
    final q = _query.trim().toLowerCase();
    final blocks = widget.symbols
        ? const <int>[]
        : [
            for (final b in userBlocks(doc))
              if (q.isEmpty || doc.entityName(b).toLowerCase().contains(q)) b,
          ];
    final categories = [
      for (final c in widget.library.categories)
        if (items.any((i) => i.category == c)) c,
    ];
    Widget tile(Key key, String name, List<List<Point2>> outlines, LibraryPick pick) => SizedBox(
      width: 112,
      child: InkWell(
        key: key,
        borderRadius: BorderRadius.circular(8),
        onTap: () => Navigator.of(context).pop(pick),
        child: Padding(
          padding: const EdgeInsets.all(6),
          child: Column(
            children: [
              SizedBox(
                width: 72,
                height: 72,
                child: CustomPaint(painter: _Thumbnail(outlines, theme.colorScheme.onSurface)),
              ),
              const SizedBox(height: 4),
              Text(name, textAlign: TextAlign.center, maxLines: 2, style: theme.textTheme.bodySmall),
            ],
          ),
        ),
      ),
    );
    return Column(
      children: [
        Padding(
          padding: const EdgeInsets.symmetric(horizontal: 16),
          child: TextField(
            key: const Key('librarySearch'),
            decoration: InputDecoration(
              prefixIcon: const Icon(Icons.search),
              hintText: widget.symbols ? l.searchSymbols : l.searchLibrary,
              isDense: true,
            ),
            onChanged: (v) => setState(() => _query = v),
          ),
        ),
        Expanded(
          child: ListView(
            padding: const EdgeInsets.all(12),
            children: [
              if (items.isEmpty && blocks.isEmpty)
                Padding(padding: const EdgeInsets.all(16), child: Text(l.libraryNoMatch)),
              for (final c in categories) ...[
                Padding(
                  padding: const EdgeInsets.fromLTRB(4, 8, 4, 4),
                  child: Text(c, style: theme.textTheme.titleSmall),
                ),
                Wrap(
                  children: [
                    for (final i in items)
                      if (i.category == c)
                        tile(Key('library-${i.id}'), i.name, [
                          for (final s in i.shapes) ...s.outline(),
                        ], LibraryPick.item(widget.library, i)),
                  ],
                ),
              ],
              if (blocks.isNotEmpty) ...[
                Padding(
                  padding: const EdgeInsets.fromLTRB(4, 8, 4, 4),
                  child: Text(l.yourBlocks, style: theme.textTheme.titleSmall),
                ),
                Wrap(
                  children: [
                    for (final b in blocks)
                      tile(Key('block-$b'), doc.entityName(b), blockOutlines(doc, b), LibraryPick.block(b)),
                  ],
                ),
              ],
            ],
          ),
        ),
      ],
    );
  }
}

/// Outlines fitted into the box, y up.
class _Thumbnail extends CustomPainter {
  _Thumbnail(this.outlines, this.colour);

  final List<List<Point2>> outlines;
  final Color colour;

  @override
  void paint(Canvas canvas, Size size) {
    var x0 = double.infinity, y0 = double.infinity, x1 = -double.infinity, y1 = -double.infinity;
    for (final o in outlines) {
      for (final p in o) {
        x0 = math.min(x0, p.x);
        y0 = math.min(y0, p.y);
        x1 = math.max(x1, p.x);
        y1 = math.max(y1, p.y);
      }
    }
    if (!x0.isFinite) return;
    final w = math.max(x1 - x0, 1.0), h = math.max(y1 - y0, 1.0);
    final s = math.min((size.width - 4) / w, (size.height - 4) / h);
    final ox = (size.width - w * s) / 2, oy = (size.height - h * s) / 2;
    Offset map(Point2 p) => Offset(ox + (p.x - x0) * s, size.height - oy - (p.y - y0) * s);
    final paint = Paint()
      ..color = colour
      ..style = PaintingStyle.stroke
      ..strokeWidth = 1;
    for (final o in outlines) {
      if (o.length < 2) continue;
      final path = Path()..moveTo(map(o.first).dx, map(o.first).dy);
      for (final p in o.skip(1)) {
        path.lineTo(map(p).dx, map(p).dy);
      }
      canvas.drawPath(path, paint);
    }
  }

  @override
  bool shouldRepaint(_Thumbnail old) => old.outlines != outlines || old.colour != colour;
}
