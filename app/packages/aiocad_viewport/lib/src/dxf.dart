// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:convert';

/// The DXF versions export can write, newest first, with the names users know them by.
const dxfVersions = <String, String>{
  'AC1032': 'AutoCAD 2018',
  'AC1027': 'AutoCAD 2013',
  'AC1024': 'AutoCAD 2010',
  'AC1021': 'AutoCAD 2007',
  'AC1018': 'AutoCAD 2004',
  'AC1015': 'AutoCAD 2000',
  'AC1009': 'AutoCAD R12',
};

/// The name users know a DXF or DWG version by ("AC1014": "AutoCAD R14"), or the code itself.
String drawingVersionName(String version) =>
    dxfVersions[version] ??
    const {
      'AC1014': 'AutoCAD R14',
      'AC1012': 'AutoCAD R13',
      'AC1006': 'AutoCAD R10',
      'AC1004': 'AutoCAD R9 or earlier',
    }[version] ??
    version;

/// The DWG versions export (experimental, through libdxfrw) can write, newest first.
const dwgVersions = <String, String>{
  'AC1032': 'AutoCAD 2018',
  'AC1027': 'AutoCAD 2013',
  'AC1024': 'AutoCAD 2010',
  'AC1021': 'AutoCAD 2007',
  'AC1018': 'AutoCAD 2004',
  'AC1015': 'AutoCAD 2000',
};

/// What a DXF import or export did (ADR-016): entities converted, kept unshown (written back
/// on export) and left out, by DXF record type, plus notes worth telling the user.
class DxfReport {
  const DxfReport({
    required this.version,
    required this.converted,
    this.kept = const {},
    this.leftOut = const {},
    this.notes = const [],
  });

  factory DxfReport.fromJson(String json) {
    final m = jsonDecode(json) as Map<String, dynamic>;
    Map<String, int> counts(Object? o) => {for (final e in (o as Map? ?? {}).entries) '${e.key}': e.value as int};
    return DxfReport(
      version: m['version'] as String? ?? '',
      converted: m['converted'] as int? ?? 0,
      kept: counts(m['kept']),
      leftOut: counts(m['left_out']),
      notes: [for (final n in m['notes'] as List? ?? const []) '$n'],
    );
  }

  final String version;
  final int converted;
  final Map<String, int> kept;
  final Map<String, int> leftOut;
  final List<String> notes;

  int get keptCount => kept.values.fold(0, (a, b) => a + b);
  int get leftOutCount => leftOut.values.fold(0, (a, b) => a + b);

  /// True when the user should be told something: content not shown, not written, or notes.
  bool get hasNotice => keptCount > 0 || leftOutCount > 0 || notes.isNotEmpty;
}
