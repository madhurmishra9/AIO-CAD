// SPDX-License-Identifier: GPL-3.0-or-later
// Display units for lengths. The engine stores millimetres; the document setting "units" only
// changes how lengths are shown and typed. Expressions ("2*40 + 5") arrive in M2.

/// The values the engine accepts for the document's "units" property.
const lengthUnits = ['mm', 'cm', 'm', 'in', 'ft-in'];

const _mmPer = {'mm': 1.0, 'cm': 10.0, 'm': 1000.0, 'in': 25.4};

String _trim(double v, int decimals) {
  var s = v.toStringAsFixed(decimals);
  if (s.contains('.')) s = s.replaceFirst(RegExp(r'\.?0+$'), '');
  return s == '-0' ? '0' : s;
}

/// [mm] in [unit], e.g. `120`, `12.5`, `4.724`, or `1' 3.75"` for ft-in.
String formatLength(double mm, String unit) {
  if (unit == 'ft-in') {
    final inches = mm / 25.4;
    final sign = inches < 0 ? '-' : '';
    final a = inches.abs();
    var feet = (a / 12).floor();
    var rest = double.parse((a - feet * 12).toStringAsFixed(3));
    if (rest >= 12) {
      feet += 1;
      rest -= 12;
    }
    return feet == 0 ? '$sign${_trim(rest, 3)}"' : '$sign$feet\' ${_trim(rest, 3)}"';
  }
  final per = _mmPer[unit] ?? 1.0;
  final decimals = switch (unit) {
    'mm' => 3,
    'cm' => 4,
    'in' => 4,
    _ => 6,
  };
  return _trim(mm / per, decimals);
}

final _number = RegExp(r'^[+-]?(\d+(\.\d*)?|\.\d+)$');
final _feetInches = RegExp(r"""^([+-])?\s*(?:(\d+(?:\.\d*)?)\s*')?\s*(?:(\d+(?:\.\d*)?)\s*(?:"|''|in)?)?$""");

/// Parses a length typed in [unit] into millimetres, or null if it isn't one. Plain numbers are
/// in [unit] (inches for ft-in); ft-in also takes `5'`, `5' 3"`, `5'3.5`, `3"`.
double? parseLength(String text, String unit) {
  final t = text.trim().replaceAll(',', '.');
  if (t.isEmpty) return null;
  if (unit != 'ft-in') {
    if (!_number.hasMatch(t)) return null;
    return double.parse(t) * (_mmPer[unit] ?? 1.0);
  }
  if (_number.hasMatch(t)) return double.parse(t) * 25.4;
  final m = _feetInches.firstMatch(t);
  if (m == null || (m.group(2) == null && m.group(3) == null)) return null;
  final feet = m.group(2) == null ? 0.0 : double.parse(m.group(2)!);
  final inches = m.group(3) == null ? 0.0 : double.parse(m.group(3)!);
  final v = (feet * 12 + inches) * 25.4;
  return m.group(1) == '-' ? -v : v;
}

/// The unit's suffix in input fields (none for ft-in, whose text carries ' and ").
String formatScale(double k) => k >= 1 ? '1:${_trim(k, 3)}' : '${_trim(1 / k, 3)}:1';

/// Reads 1:50, 2:1 or 50 (for 1:50) as the number of mm that one mm shows; null if it is neither.
double? parseScale(String text) {
  final parts = [for (final p in text.replaceAll(',', '.').split(':')) double.tryParse(p.trim())];
  final k = switch (parts) {
    [final n?] => n,
    [final a?, final b?] when a > 0 => b / a,
    _ => null,
  };
  return k != null && k.isFinite && k >= 1e-6 && k <= 1e6 ? k : null;
}

String unitSuffix(String unit) => unit == 'ft-in' ? '' : unit;

/// An area (mm²) in [unit] squared, with its suffix: `1200 mm²`, `2.5 m²`, `37.5 ft²` for ft-in.
String formatArea(double mm2, String unit) {
  switch (unit) {
    case 'ft-in':
      return '${_trim(mm2 / (304.8 * 304.8), 3)} ft²';
    case 'in':
      return '${_trim(mm2 / (25.4 * 25.4), 3)} in²';
    default:
      final per = _mmPer[unit] ?? 1.0;
      return '${_trim(mm2 / (per * per), unit == 'mm' ? 2 : 4)} $unit²';
  }
}

/// A volume (mm³) in [unit] cubed, with its suffix; ft³ for ft-in.
String formatVolume(double mm3, String unit) {
  final (per, name) = unit == 'ft-in' ? (304.8, 'ft') : (_mmPer[unit] ?? 1.0, unit);
  return '${_trim(mm3 / (per * per * per), unit == 'mm' ? 1 : 4)} $name³';
}

/// What something weighs: grams below a kilogram; pounds in inch and ft-in documents. Tables on
/// sheets have it from the core (sheet/drawing.cpp), the same.
String formatMass(double kg, String unit) {
  if (unit == 'in' || unit == 'ft-in') return '${_trim(kg / 0.45359237, 3)} lb';
  return kg < 1 ? '${_trim(kg * 1000, 1)} g' : '${_trim(kg, 3)} kg';
}

/// Degrees, up to 4 decimals: `45°`, `33.6901°`.
String formatDegrees(double deg) => '${_trim(deg, 4)}°';

/// A floor area (mm²) as plans give it (M3 Decision 5): ft² for inch and ft-in documents,
/// m² otherwise. Matches the room labels the core draws.
String formatFloorArea(double mm2, String unit) => unit == 'in' || unit == 'ft-in'
    ? '${(mm2 / (304.8 * 304.8)).toStringAsFixed(1)} ft²'
    : '${(mm2 / 1e6).toStringAsFixed(2)} m²';

/// A number without trailing zeros.
String formatNumber(double v, [int decimals = 4]) {
  var t = v.toStringAsFixed(decimals);
  if (t.contains('.')) t = t.replaceFirst(RegExp(r'\.?0+$'), '');
  return t == '-0' ? '0' : t;
}
