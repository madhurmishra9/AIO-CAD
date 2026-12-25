// SPDX-License-Identifier: GPL-3.0-or-later
// What a body is made of: a name and a density. The list only fills them in; both can be typed.
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../ui/dialogs.dart';
import '../ui/panels.dart' show ValueField;

/// Usual densities, in kg/m³.
const materials = {
  'Steel': 7850.0,
  'Stainless steel': 8000.0,
  'Cast iron': 7200.0,
  'Aluminium': 2700.0,
  'Brass': 8500.0,
  'Bronze': 8800.0,
  'Copper': 8960.0,
  'Titanium': 4500.0,
  'Zinc': 7130.0,
  'ABS': 1050.0,
  'PLA': 1240.0,
  'PETG': 1270.0,
  'Nylon': 1140.0,
  'Polycarbonate': 1200.0,
  'Acetal (POM)': 1410.0,
  'Acrylic': 1180.0,
  'Polyethylene': 950.0,
  'PTFE': 2200.0,
  'Rubber': 1200.0,
  'Glass': 2500.0,
  'Concrete': 2400.0,
  'Oak': 700.0,
  'Pine': 500.0,
  'Plywood': 600.0,
  'MDF': 750.0,
};

class MaterialFields extends StatelessWidget {
  const MaterialFields({super.key, required this.session, required this.body});

  final DocumentSession session;
  final int body;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final doc = session.document;
    void set(String name, double? density) => session.edit(l.opMaterial, () {
      doc.setString(body, 'material', name);
      if (density != null) doc.setNumber(body, 'density', density);
    });
    return Row(
      children: [
        Expanded(
          flex: 5,
          child: ValueField(
            key: Key('prop-material-$body'),
            label: l.propMaterial,
            value: doc.getString(body, 'material'),
            // One of the list brings its density; without a name there is none.
            onCommit: (text) {
              final known = materials.entries.where((m) => m.key.toLowerCase() == text.toLowerCase()).firstOrNull;
              set(known?.key ?? text, known?.value ?? (text.isEmpty ? 0 : null));
            },
          ),
        ),
        PopupMenuButton<String>(
          key: Key('pick-material-$body'),
          tooltip: l.pickMaterial,
          icon: const Icon(Icons.arrow_drop_down),
          onSelected: (name) {
            try {
              set(name, materials[name] ?? 0);
            } on Object catch (e) {
              showError(context, e);
            }
          },
          itemBuilder: (_) => [
            PopupMenuItem(value: '', child: Text(l.materialNone)),
            for (final m in materials.keys) PopupMenuItem(key: Key('material-$m'), value: m, child: Text(m)),
          ],
        ),
        Expanded(
          flex: 6,
          child: ValueField(
            key: Key('prop-density-$body'),
            label: l.propDensity,
            value: formatNumber(doc.getNumber(body, 'density')),
            suffix: 'kg/m³',
            numeric: true,
            onCommit: (text) {
              final v = double.tryParse(text.replaceAll(',', '.'));
              if (v == null) throw FormatException(l.notANumber(text));
              session.edit(l.opMaterial, () => doc.setNumber(body, 'density', v));
            },
          ),
        ),
      ],
    );
  }
}
