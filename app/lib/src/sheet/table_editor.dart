// SPDX-License-Identifier: GPL-3.0-or-later
// Editing a table's cells, rows and columns (M6): changed together, as one step to undo.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';

/// Shows the cells of table [id] and applies what was changed.
Future<void> editTable(BuildContext context, DocumentSession session, int id) => showDialog<void>(
  context: context,
  builder: (_) => _TableDialog(session: session, id: id),
);

class _TableDialog extends StatefulWidget {
  const _TableDialog({required this.session, required this.id});

  final DocumentSession session;
  final int id;

  @override
  State<_TableDialog> createState() => _TableDialogState();
}

class _TableDialogState extends State<_TableDialog> {
  late final AiocadDocument _doc = widget.session.document;
  late final List<double> _heights = [..._doc.getNumbers(widget.id, 'rows')];
  late final List<TextEditingController> _widths = [
    for (final w in _doc.getNumbers(widget.id, 'columns')) TextEditingController(text: formatNumber(w)),
  ];
  late final List<List<TextEditingController>> _cells = () {
    final all = _doc.getStrings(widget.id, 'cells');
    final n = _widths.length;
    return [
      for (var r = 0; r < _heights.length; ++r)
        [for (var c = 0; c < n; ++c) TextEditingController(text: all[r * n + c])],
    ];
  }();
  final _gone = <TextEditingController>[]; // still shown until the next frame
  String? _error;

  @override
  void dispose() {
    for (final c in [..._widths, ..._cells.expand((r) => r), ..._gone]) {
      c.dispose();
    }
    super.dispose();
  }

  void _addRow() => setState(() {
    _heights.add(_heights.last);
    _cells.add([for (final _ in _widths) TextEditingController()]);
  });

  void _addColumn() => setState(() {
    _widths.add(TextEditingController(text: _widths.last.text));
    for (final r in _cells) {
      r.add(TextEditingController());
    }
  });

  void _dropRow(int r) => setState(() {
    _heights.removeAt(r);
    _gone.addAll(_cells.removeAt(r));
  });

  void _dropColumn(int c) => setState(() {
    _gone.add(_widths.removeAt(c));
    for (final r in _cells) {
      _gone.add(r.removeAt(c));
    }
  });

  void _apply() {
    final l = AppLocalizations.of(context);
    final widths = [for (final w in _widths) double.tryParse(w.text.trim().replaceAll(',', '.'))];
    if (widths.any((w) => w == null || !(w > 0) || !w.isFinite)) {
      setState(() => _error = l.tableBadWidth);
      return;
    }
    try {
      widget.session.edit(l.opChange(l.tableCells), () {
        _doc
          ..setNumbers(widget.id, 'columns', widths.cast<double>())
          ..setNumbers(widget.id, 'rows', _heights)
          ..setStrings(widget.id, 'cells', [for (final r in _cells) ...r.map((c) => c.text)]);
      });
      Navigator.of(context).pop();
    } on AiocadCoreException catch (e) {
      setState(() => _error = e.message);
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    Widget field(Key key, TextEditingController c, {bool number = false}) => Padding(
      padding: const EdgeInsets.all(2),
      child: SizedBox(
        width: 120,
        child: TextField(
          key: key,
          controller: c,
          keyboardType: number ? const TextInputType.numberWithOptions(decimal: true) : null,
          decoration: InputDecoration(isDense: true, border: const OutlineInputBorder(), suffixText: number ? 'mm' : null),
        ),
      ),
    );
    return AlertDialog(
      title: Text(l.tableCells),
      content: SingleChildScrollView(
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            SingleChildScrollView(
              scrollDirection: Axis.horizontal,
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(l.tableWidths, style: Theme.of(context).textTheme.labelMedium),
                  Row(
                    children: [
                      for (final (c, w) in _widths.indexed) field(Key('tableWidth-$c'), w, number: true),
                      IconButton(
                        key: const Key('tableAddColumn'),
                        tooltip: l.tableAddColumn,
                        onPressed: _addColumn,
                        icon: const Icon(Icons.add),
                      ),
                    ],
                  ),
                  if (_widths.length > 1)
                    Row(
                      children: [
                        for (var c = 0; c < _widths.length; ++c)
                          SizedBox(
                            width: 124,
                            child: IconButton(
                              key: Key('tableDropColumn-$c'),
                              tooltip: l.tableDropColumn,
                              onPressed: () => _dropColumn(c),
                              icon: const Icon(Icons.delete_outline, size: 18),
                            ),
                          ),
                      ],
                    ),
                  const SizedBox(height: 8),
                  for (final (r, row) in _cells.indexed)
                    Row(
                      children: [
                        for (final (c, cell) in row.indexed) field(Key('tableCell-$r-$c'), cell),
                        if (_cells.length > 1)
                          IconButton(
                            key: Key('tableDropRow-$r'),
                            tooltip: l.tableDropRow,
                            onPressed: () => _dropRow(r),
                            icon: const Icon(Icons.delete_outline, size: 18),
                          ),
                      ],
                    ),
                ],
              ),
            ),
            TextButton.icon(
              key: const Key('tableAddRow'),
              onPressed: _addRow,
              icon: const Icon(Icons.add),
              label: Text(l.tableAddRow),
            ),
            if (_error case final e?)
              Text(e, key: const Key('tableError'), style: TextStyle(color: Theme.of(context).colorScheme.error)),
          ],
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(key: const Key('tableApply'), onPressed: _apply, child: Text(l.ok)),
      ],
    );
  }
}
