// SPDX-License-Identifier: GPL-3.0-or-later
// Properties of a sheet, its title block and its views.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../ui/dialogs.dart';
import '../ui/draft_panels.dart' show NumberPropField, PointPropField;
import '../ui/panels.dart';
import 'sheet_tabs.dart';

void _try(BuildContext context, void Function() edit) {
  try {
    edit();
  } on Object catch (e) {
    showError(context, e);
  }
}

Widget _choice(
  String key,
  String label,
  String? value,
  List<(String, String)> items,
  ValueChanged<String> onChanged,
) => Padding(
  padding: const EdgeInsets.only(bottom: 8),
  child: DropdownButtonFormField<String>(
    // Rebuilt when the value changes elsewhere (undo).
    key: Key('$key-$value'),
    initialValue: value,
    isExpanded: true,
    decoration: InputDecoration(labelText: label, isDense: true),
    items: [
      for (final (v, name) in items) DropdownMenuItem(value: v, child: Text(name, overflow: TextOverflow.ellipsis)),
    ],
    onChanged: (v) {
      if (v != null) onChanged(v);
    },
  ),
);

Widget _toggle(BuildContext context, DocumentSession s, int id, String prop, String label) {
  final l = AppLocalizations.of(context);
  return SwitchListTile(
    key: Key('prop-$prop-$id'),
    contentPadding: EdgeInsets.zero,
    title: Text(label),
    value: s.document.getBool(id, prop),
    onChanged: (v) => _try(context, () => s.edit(l.opChange(label), () => s.document.setBool(id, prop, v))),
  );
}

/// A text with automatic parts as it reads on the sheet; null if it has none.
String? _filled(String text, Map<String, String> texts) {
  final out = text.replaceAllMapped(RegExp(r'\{(\w+)\}'), (m) => texts[m[1]] ?? m[0]!);
  return out == text ? null : out;
}

/// What to fill in on an insert of a block with fields.
List<Widget> blockFieldEditors(BuildContext context, DocumentSession s, int insert) {
  final l = AppLocalizations.of(context);
  final texts = s.sheet == 0 ? const <String, String>{} : s.document.sheetsInfo[s.sheet]?.texts ?? const {};
  return [
    for (final f in s.document.blockFields(insert))
      ValueField(
        key: Key('field-${f.tag}-$insert'),
        label: f.prompt.isEmpty ? f.tag : f.prompt,
        value: f.text,
        helper: _filled(f.text, texts),
        onCommit: (t) => s.edit(l.opChange(f.prompt), () => s.document.setBlockField(insert, f.tag, t)),
      ),
  ];
}

/// The sheet that shows: its paper, and what is written in its title block.
class SheetProperties extends StatelessWidget {
  const SheetProperties({super.key, required this.session});

  final DocumentSession session;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session, doc = s.document, id = s.sheet;
    final theme = Theme.of(context);
    final info = doc.sheetsInfo;
    final sheet = info[id];
    if (sheet == null) return const SizedBox();
    void set(String label, void Function() change) => _try(context, () => s.edit(l.opChange(label), change));
    final paper = doc.getString(id, 'paper');
    final landscape = doc.getBool(id, 'landscape');
    var title = '';
    if (sheet.title != 0) {
      final block = doc.getRef(sheet.title, 'block').id;
      final source = doc.getString(block, 'source');
      title = source.startsWith('title:') ? source.substring(6) : '#$block';
    }
    final titles = titleBlockChoices(l, doc, info);
    return ListView(
      key: const Key('sheetProperties'),
      padding: const EdgeInsets.all(16),
      children: [
        Text(l.typeSheet, style: theme.textTheme.labelMedium),
        const SizedBox(height: 8),
        ValueField(
          key: Key('prop-name-$id'),
          label: l.propName,
          value: s.nameOf(id),
          onCommit: (t) {
            if (t.trim().isNotEmpty) s.rename(l.renameSheet, id, t.trim());
          },
        ),
        _choice('prop-paper', l.sheetPaper, paper, [
          for (final p in info.papers) (p, p),
        ], (v) => set(l.sheetPaper, () => doc.setPaper(id, v, landscape: landscape))),
        _choice(
          'prop-landscape',
          l.sheetOrientation,
          landscape ? 'landscape' : 'portrait',
          [('landscape', l.sheetLandscape), ('portrait', l.sheetPortrait)],
          (v) => set(l.sheetOrientation, () => doc.setPaper(id, paper, landscape: v == 'landscape')),
        ),
        _choice('prop-projection', l.sheetProjection, doc.getString(id, 'projection'), [
          ('first', l.projectionFirst),
          ('third', l.projectionThird),
        ], (v) => set(l.sheetProjection, () => doc.setString(id, 'projection', v))),
        NumberPropField(session: s, id: id, prop: 'text_height', label: l.sheetTextHeight),
        _toggle(context, s, id, 'frame', l.sheetFrame),
        const SizedBox(height: 8),
        _choice(
          'prop-title',
          l.sheetTitleBlock,
          titles.any((t) => t.$1 == title) ? title : null,
          titles,
          (v) => set(l.sheetTitleBlock, () => doc.setTitleBlock(id, v)),
        ),
        if (sheet.title != 0) ...blockFieldEditors(context, s, sheet.title),
      ],
    );
  }
}

/// A scale as 1:2 or 2:1, one of the standard ones or any other.
class ScaleField extends StatelessWidget {
  const ScaleField({super.key, required this.session, required this.view});

  final DocumentSession session;
  final int view;

  void _set(BuildContext context, double k) {
    final l = AppLocalizations.of(context);
    session.edit(l.opChange(l.sheetScale), () => setViewScale(session.document, view, k));
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        Expanded(
          child: ValueField(
            key: Key('prop-scale-$view'),
            label: l.sheetScale,
            value: formatScale(session.document.getNumber(view, 'scale')),
            onCommit: (t) {
              final k = parseScale(t);
              if (k == null) throw FormatException(l.scaleFormat);
              _set(context, k);
            },
          ),
        ),
        PopupMenuButton<double>(
          key: const Key('scales'),
          tooltip: l.sheetScale,
          icon: const Icon(Icons.arrow_drop_down),
          onSelected: (k) => _try(context, () => _set(context, k)),
          itemBuilder: (context) => [
            for (final k in session.document.sheetsInfo.scales)
              PopupMenuItem(value: k, child: Text(formatScale(k))),
          ],
        ),
      ],
    );
  }
}

/// Another scale for a view, and for those in line with it. A view of the drawing keeps showing the
/// same of it, so its frame grows or shrinks.
void setViewScale(AiocadDocument doc, int view, double scale) {
  final before = doc.getNumber(view, 'scale');
  // Views in line share a scale: the one they come from sets it.
  var of = view;
  for (var i = 0; i < 100 && doc.getString(of, 'align') != 'none'; ++i) {
    of = doc.getRef(of, 'parent').id;
  }
  for (final id in {view, of}) {
    doc.setNumber(id, 'scale', scale);
    if (doc.getString(id, 'kind') == 'model') {
      for (final p in const ['width', 'height']) {
        doc.setNumber(id, p, doc.getNumber(id, p) * before / scale);
      }
    }
  }
}

/// The properties of a view.
List<Widget> viewProperties(BuildContext context, DocumentSession s, int id) {
  final l = AppLocalizations.of(context);
  final doc = s.document;
  final kind = doc.getString(id, 'kind'), part = kind != 'model';
  final section = part && doc.getPoints(id, 'cut').isNotEmpty;
  final aligned = doc.getString(id, 'align') != 'none';
  void set(String label, void Function() change) => _try(context, () => s.edit(l.opChange(label), change));
  final hidden = doc.getRefs(id, 'hidden');
  final hideable = switch (kind) {
    'part' => s.bodies,
    'assembly' => doc.listIn('instance', doc.getRef(id, 'assembly').id),
    _ => s.layers,
  };
  final shows = switch (kind) {
    'part' => l.viewBodies,
    'assembly' => l.viewParts,
    _ => l.viewLayers,
  };
  return [
    ValueField(
      key: Key('prop-name-$id'),
      label: l.propName,
      value: s.nameOf(id),
      onCommit: (t) {
        if (t.trim().isNotEmpty) s.rename(l.opChange(l.propName), id, t.trim());
      },
    ),
    ScaleField(session: s, view: id),
    PointPropField(session: s, id: id, prop: 'position', label: l.propPosition),
    if (aligned)
      Align(
        alignment: AlignmentDirectional.centerStart,
        child: TextButton(
          key: Key('unalign-$id'),
          onPressed: () => set(l.viewUnalign, () => doc.setString(id, 'align', 'none')),
          child: Text(l.viewUnalign),
        ),
      ),
    if (!part) ...[
      if (doc.floors case final floors when floors.length > 1)
        _choice(
          'prop-floor',
          l.floorShown,
          '${doc.getRef(id, 'floor').id}',
          [for (final f in floors) ('${f.id}', f.name)],
          (v) => set(l.floorShown, () => doc.setRef(id, 'floor', EntityRef(int.parse(v)))),
        ),
      NumberPropField(session: s, id: id, prop: 'width', label: l.propWidth),
      NumberPropField(session: s, id: id, prop: 'height', label: l.propHeight),
    ],
    if (part) ...[
      SwitchListTile(
        key: Key('prop-hidden_lines-$id'),
        contentPadding: EdgeInsets.zero,
        title: Text(l.viewHiddenLines),
        value: doc.getString(id, 'hidden_lines') == 'dashed',
        onChanged: (v) => set(l.viewHiddenLines, () => doc.setString(id, 'hidden_lines', v ? 'dashed' : 'none')),
      ),
      _toggle(context, s, id, 'tangent_edges', l.viewTangentEdges),
    ],
    if (section) ...[
      ValueField(
        key: Key('prop-letter-$id'),
        label: l.viewLetter,
        value: doc.getString(id, 'letter'),
        onCommit: (t) => s.edit(l.opChange(l.viewLetter), () => doc.setString(id, 'letter', t.trim())),
      ),
      _toggle(context, s, id, 'flip', l.viewFlip),
    ],
    _toggle(context, s, id, 'caption', l.viewCaption),
    if (hideable.isNotEmpty)
      ExpansionTile(
        key: Key('shown-$id'),
        tilePadding: EdgeInsets.zero,
        title: Text(shows),
        children: [
          for (final h in hideable)
            CheckboxListTile(
              key: Key('shows-$h'),
              dense: true,
              title: Text(s.nameOf(h)),
              value: !hidden.contains(h),
              onChanged: (v) => set(
                shows,
                () => doc.setRefs(id, 'hidden', [
                  for (final x in hidden)
                    if (x != h) x,
                  if (v != true) h,
                ]),
              ),
            ),
        ],
      ),
  ];
}
