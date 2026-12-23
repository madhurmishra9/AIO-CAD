// SPDX-License-Identifier: GPL-3.0-or-later
// "Constrain automatically": lists the constraints a selection nearly keeps before adding them.
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../draft/constraint_ui.dart';
import '../model/session.dart';
import '../model/units.dart';

/// The constraints to add to [ids], or null if cancelled.
Future<List<RuleSuggestion>?> showRulesDialog(BuildContext context, DocumentSession s, List<int> ids) =>
    showDialog<List<RuleSuggestion>>(
      context: context,
      builder: (_) => _RulesDialog(session: s, ids: ids),
    );

class _RulesDialog extends StatefulWidget {
  const _RulesDialog({required this.session, required this.ids});

  final DocumentSession session;
  final List<int> ids;

  @override
  State<_RulesDialog> createState() => _RulesDialogState();
}

class _RulesDialogState extends State<_RulesDialog> {
  // As last used, while the app runs.
  static double _distance = 0.5;
  static double _angle = 1;

  late final _distanceText = TextEditingController(text: formatLength(_distance, widget.session.units));
  late final _angleText = TextEditingController(text: formatNumber(_angle));

  /// Every kind found so far, so that one that is switched off can be switched on again.
  final _kinds = <String>[];
  final _skip = <String>{};
  List<RuleSuggestion>? _found; // null while searching
  AiocadJob<List<RuleSuggestion>>? _job;
  String? _error;

  @override
  void initState() {
    super.initState();
    unawaited(_search());
  }

  @override
  void dispose() {
    _job?.cancel();
    _distanceText.dispose();
    _angleText.dispose();
    super.dispose();
  }

  Future<void> _search() async {
    _job?.cancel();
    final job = widget.session.document.inferRules(widget.ids, distance: _distance, angle: _angle, skip: _skip);
    _job = job;
    _found = null;
    _error = null;
    List<RuleSuggestion>? found;
    String? error;
    try {
      found = await job.result;
    } on AiocadCoreException catch (e) {
      error = e.message;
    }
    if (!mounted || _job != job) return; // searched again meanwhile
    setState(() {
      _found = found;
      _error = error;
      for (final s in found ?? const <RuleSuggestion>[]) {
        if (!_kinds.contains(s.kind)) _kinds.add(s.kind);
      }
    });
  }

  void _tolerances(String _) {
    final d = parseLength(_distanceText.text, widget.session.units);
    final a = double.tryParse(_angleText.text.trim().replaceAll('°', ''));
    if (d == null || !(d > 0) || a == null || !(a > 0) || (d == _distance && a == _angle)) return;
    _distance = d;
    _angle = a;
    setState(() => unawaited(_search()));
  }

  int _count(String kind) => [
    for (final s in _found ?? const <RuleSuggestion>[])
      if (s.kind == kind) s.each.length,
  ].fold(0, (a, b) => a + b);

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final found = _found;
    final total = [for (final s in found ?? const <RuleSuggestion>[]) s.each.length].fold(0, (a, b) => a + b);
    return AlertDialog(
      title: Text(l.autoRulesTitle),
      scrollable: true,
      content: SizedBox(
        width: 380,
        child: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            Row(
              children: [
                Expanded(
                  child: TextField(
                    key: const Key('rulesDistance'),
                    controller: _distanceText,
                    decoration: InputDecoration(labelText: l.autoRulesDistance),
                    onChanged: _tolerances,
                  ),
                ),
                const SizedBox(width: 16),
                Expanded(
                  child: TextField(
                    key: const Key('rulesAngle'),
                    controller: _angleText,
                    keyboardType: const TextInputType.numberWithOptions(decimal: true),
                    decoration: InputDecoration(labelText: l.autoRulesAngle, suffixText: '°'),
                    onChanged: _tolerances,
                  ),
                ),
              ],
            ),
            const SizedBox(height: 12),
            SizedBox(height: 4, child: found == null && _error == null ? const LinearProgressIndicator() : null),
            if (_error case final e?) Text(e, style: TextStyle(color: Theme.of(context).colorScheme.error)),
            if (found != null && _kinds.isEmpty) Text(l.autoRulesNone, key: const Key('rulesNone')),
            for (final kind in _kinds)
              CheckboxListTile(
                key: Key('rules:$kind'),
                dense: true,
                contentPadding: EdgeInsets.zero,
                secondary: RuleSymbol(kind, size: 22),
                title: Text(ruleLabel(l, kind)),
                subtitle: found == null || _skip.contains(kind) ? null : Text('${_count(kind)}'),
                value: !_skip.contains(kind),
                // Without one kind, others may say something that it implied.
                onChanged: (v) {
                  v! ? _skip.remove(kind) : _skip.add(kind);
                  setState(() => unawaited(_search()));
                },
              ),
            if (total > 0) ...[
              const SizedBox(height: 8),
              Text(l.autoRulesMoves, style: Theme.of(context).textTheme.bodySmall),
            ],
          ],
        ),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(
          key: const Key('rulesAdd'),
          onPressed: total == 0 ? null : () => Navigator.of(context).pop(found),
          child: Text(l.autoRulesAdd(total)),
        ),
      ],
    );
  }
}
