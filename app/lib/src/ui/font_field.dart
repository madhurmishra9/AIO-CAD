// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import 'dialogs.dart';

/// The fonts that come with the app, as texts name them.
const _builtIn = ['standard', 'simplex', 'sans', 'sans-bold'];

/// Which font texts have: one of the app's, or one whose file is in the document. A letter it lacks
/// is taken from the app's own.
class FontField extends StatefulWidget {
  const FontField({super.key, required this.session, required this.ids, this.prop = 'font'});

  final DocumentSession session;
  final List<int> ids;
  final String prop;

  @override
  State<FontField> createState() => _FontFieldState();
}

class _FontFieldState extends State<FontField> {
  static const _add = '+';
  int _asked = 0;

  DocumentSession get session => widget.session;
  List<int> get ids => widget.ids;
  String get prop => widget.prop;

  Future<void> _pick(BuildContext context, AppLocalizations l) async {
    try {
      final file = await session.pickFont?.call();
      if (file == null || ids.any((id) => id != AC_ENTITY_DOCUMENT && !session.document.exists(id))) return;
      session.addFont(l.opChange(l.propFont), ids, file, prop: prop);
    } catch (e) {
      if (context.mounted) showError(context, e);
    } finally {
      if (mounted) setState(() => ++_asked);
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final own = session.fontNames;
    final now = {for (final id in ids) session.document.getString(id, prop)};
    final one = now.length == 1 && (_builtIn.contains(now.single) || own.containsKey(now.single)) ? now.single : null;
    DropdownMenuItem<String> item(String value, String name) =>
        DropdownMenuItem(value: value, child: Text(name, overflow: TextOverflow.ellipsis));
    return Padding(
      key: Key('prop-$prop-${ids.first}'),
      padding: const EdgeInsets.only(bottom: 8),
      child: DropdownButtonFormField<String>(
        // Made anew when the font changes, and after "Add font file...", which is no font.
        key: ValueKey((one, _asked)),
        initialValue: one,
        isExpanded: true,
        decoration: InputDecoration(labelText: l.propFont, isDense: true),
        items: [
          item('standard', l.fontStandard),
          item('simplex', l.fontSimplex),
          item('sans', l.fontSans),
          item('sans-bold', l.fontSansBold),
          for (final MapEntry(:key, :value) in own.entries) item(key, value),
          item(_add, l.fontAdd),
        ],
        onChanged: (v) {
          if (v == null || v == one) return;
          if (v == _add) {
            _pick(context, l);
            return;
          }
          try {
            session.setFont(l.opChange(l.propFont), ids, v, prop: prop);
          } catch (e) {
            showError(context, e);
          }
        },
      ),
    );
  }
}
