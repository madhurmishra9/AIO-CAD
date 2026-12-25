// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import 'dialogs.dart';
import 'draft_panels.dart';
import 'font_field.dart';
import 'panels.dart';

const _sizes = ['dim_text_height', 'dim_arrow_size', 'dim_text_gap', 'dim_ext_offset', 'dim_ext_beyond'];
const _tips = ['arrow', 'tick', 'dot', 'none'];
const _look = [..._sizes, 'dim_precision', 'dim_tip', 'dim_rounding', 'dim_factor', 'dim_suffix', 'dim_font'];

void _guard(BuildContext context, void Function() action) {
  try {
    action();
  } catch (e) {
    showError(context, e);
  }
}

/// Which style dimensions have: the document's own, or a named one. Nothing without named styles.
class DimStyleField extends StatelessWidget {
  const DimStyleField({super.key, required this.session, required this.ids});

  final DocumentSession session;
  final List<int> ids;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final doc = session.document;
    final styles = doc.list('dim_style');
    if (styles.isEmpty) return const SizedBox();
    final now = {for (final id in ids) doc.getRef(id, 'style').id};
    return Padding(
      padding: const EdgeInsets.only(bottom: 8),
      child: DropdownButtonFormField<int>(
        key: Key('prop-style-${ids.first}-${now.length == 1 ? now.single : ''}'),
        initialValue: now.length == 1 ? now.single : null,
        isExpanded: true,
        decoration: InputDecoration(labelText: l.dimStyle, isDense: true),
        items: [
          DropdownMenuItem(value: 0, child: Text(l.dimStyleOwn, overflow: TextOverflow.ellipsis)),
          for (final id in styles)
            DropdownMenuItem(
              value: id,
              child: Text(doc.entityName(id), overflow: TextOverflow.ellipsis),
            ),
        ],
        onChanged: (v) {
          if (v == null) return;
          _guard(
            context,
            () => session.edit(l.opChange(l.dimStyle), () {
              for (final id in ids) {
                doc.setRef(id, 'style', EntityRef(v));
              }
            }),
          );
        },
      ),
    );
  }
}

/// The document's own dimension style and the named ones: sizes as expression fields, what stands
/// at the ends, how lengths are written, and a multiplier for all sizes at once (as AutoCAD's
/// DIMSCALE, but applied to the values). New dimensions take the one that is chosen here.
Future<void> dimensionStyleDialog(BuildContext context, DocumentSession s) =>
    showDialog<void>(context: context, builder: (context) => _DimStyles(s));

class _DimStyles extends StatelessWidget {
  const _DimStyles(this.s);

  final DocumentSession s;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return AlertDialog(
      title: Text(l.dimStyle),
      content: SizedBox(
        width: 360,
        child: ListenableBuilder(
          listenable: s,
          builder: (context, _) => SingleChildScrollView(
            child: Column(mainAxisSize: MainAxisSize.min, children: _fields(context, l)),
          ),
        ),
      ),
      actions: [TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.close))],
    );
  }

  List<Widget> _fields(BuildContext context, AppLocalizations l) {
    final doc = s.document;
    final own = s.dimStyle == 0;
    final id = own ? AC_ENTITY_DOCUMENT : s.dimStyle;
    String label(String p) => switch (p) {
      'dim_text_height' => l.dimTextHeight,
      'dim_arrow_size' => l.dimArrowSize,
      'dim_text_gap' => l.dimTextGap,
      'dim_ext_offset' => l.dimExtOffset,
      _ => l.dimExtBeyond,
    };
    String tip(String t) => switch (t) {
      'arrow' => l.dimTipArrow,
      'tick' => l.dimTipTick,
      'dot' => l.dimTipDot,
      _ => l.dimTipNone,
    };
    return [
      Row(
        children: [
          Expanded(
            child: DropdownButtonFormField<int>(
              key: Key('dimStyleChoice-${s.dimStyle}'),
              initialValue: s.dimStyle,
              isExpanded: true,
              decoration: InputDecoration(
                labelText: l.dimStyleShown,
                isDense: true,
                helperText: l.dimStyleNew,
                helperMaxLines: 3,
              ),
              items: [
                DropdownMenuItem(value: 0, child: Text(l.dimStyleOwn, overflow: TextOverflow.ellipsis)),
                for (final i in doc.list('dim_style'))
                  DropdownMenuItem(
                    value: i,
                    child: Text(doc.entityName(i), overflow: TextOverflow.ellipsis),
                  ),
              ],
              onChanged: (v) => s.dimStyle = v ?? 0,
            ),
          ),
          IconButton(
            key: const Key('addDimStyle'),
            tooltip: l.dimStyleAdd,
            icon: const Icon(Icons.add),
            onPressed: () => _guard(context, () => _add(l, id)),
          ),
          if (!own)
            IconButton(
              key: const Key('deleteDimStyle'),
              tooltip: l.dimStyleDelete,
              icon: const Icon(Icons.delete_outline),
              onPressed: () => _guard(context, () => s.edit(l.dimStyleDelete, () => doc.removeEntity(id))),
            ),
        ],
      ),
      const SizedBox(height: 12),
      if (!own)
        ValueField(
          key: Key('dimStyleName-$id'),
          label: l.dimStyleName,
          value: doc.entityName(id),
          onCommit: (t) => s.edit(l.opDimStyle, () => doc.renameEntity(id, t.trim())),
        ),
      for (final p in _sizes) NumberPropField(session: s, id: id, prop: p, label: label(p)),
      DropdownButtonFormField<String>(
        key: Key('dim_tip-$id'),
        initialValue: doc.getString(id, 'dim_tip'),
        decoration: InputDecoration(labelText: l.dimTip, isDense: true),
        items: [for (final t in _tips) DropdownMenuItem(value: t, child: Text(tip(t)))],
        onChanged: (v) {
          if (v != null) _guard(context, () => s.edit(l.opDimStyle, () => doc.setString(id, 'dim_tip', v)));
        },
      ),
      const SizedBox(height: 8),
      DropdownButtonFormField<int>(
        key: Key(own ? 'dim_precision' : 'dim_precision-$id'),
        initialValue: doc.getInt(id, 'dim_precision'),
        decoration: InputDecoration(labelText: l.dimPrecision, isDense: true),
        items: [for (var i = 0; i <= 8; ++i) DropdownMenuItem(value: i, child: Text('$i'))],
        onChanged: (v) {
          if (v != null) _guard(context, () => s.edit(l.opDimStyle, () => doc.setInt(id, 'dim_precision', v)));
        },
      ),
      const SizedBox(height: 8),
      FontField(session: s, ids: [id], prop: 'dim_font'),
      NumberPropField(session: s, id: id, prop: 'dim_rounding', label: l.dimRounding),
      NumberPropField(session: s, id: id, prop: 'dim_factor', label: l.dimFactor, expect: ExprExpect.number),
      ValueField(
        key: Key('dim_suffix-$id'),
        label: l.dimSuffix,
        value: doc.getString(id, 'dim_suffix'),
        spaces: true,
        onCommit: (t) => s.edit(l.opDimStyle, () => doc.setString(id, 'dim_suffix', t)),
      ),
      ValueField(
        key: const Key('dimScaleAll'),
        label: l.dimScaleAll,
        value: '',
        helper: l.dimScaleHint,
        numeric: true,
        clearOnCommit: true,
        onCommit: (text) {
          if (text.trim().isEmpty) return;
          final f = AiocadCore.instance!.evaluate(text, document: doc, expect: ExprExpect.number).value;
          if (!(f > 0)) throw FormatException(l.draftScalePositive);
          s.edit(l.opDimStyle, () {
            for (final p in _sizes) {
              doc.setNumber(id, p, doc.getNumber(id, p) * f);
            }
          });
        },
      ),
    ];
  }

  /// A new style starts as the one that is shown.
  void _add(AppLocalizations l, int from) {
    final doc = s.document;
    final names = {for (final id in doc.list('dim_style')) doc.entityName(id).toLowerCase()};
    var n = 1;
    while (names.contains(l.dimStyleNumbered(n).toLowerCase())) {
      ++n;
    }
    s.dimStyle = s.edit(l.dimStyleAdd, () {
      final id = doc.createEntity('dim_style', name: l.dimStyleNumbered(n));
      for (final p in _look) {
        if (_sizes.contains(p) || p == 'dim_rounding' || p == 'dim_factor') {
          doc.setNumber(id, p, doc.getNumber(from, p));
        } else if (p == 'dim_precision') {
          doc.setInt(id, p, doc.getInt(from, p));
        } else {
          doc.setString(id, p, doc.getString(from, p));
        }
      }
      return id;
    });
  }
}
