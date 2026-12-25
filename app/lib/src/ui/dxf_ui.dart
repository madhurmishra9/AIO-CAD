// SPDX-License-Identifier: GPL-3.0-or-later
// DXF and DWG import notice, report dialog, and the "Export as DXF" and "Export as DWG" flows
// (ADR-016, ADR-005).
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/workspace.dart';
import 'dialogs.dart';

/// Shown above the drawing after a DXF or DWG import that couldn't show everything, until dismissed.
class DxfImportBanner extends StatelessWidget {
  const DxfImportBanner({super.key, required this.session});

  final DocumentSession session;

  @override
  Widget build(BuildContext context) {
    final r = session.importReport;
    if (r == null) return const SizedBox.shrink();
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    return Material(
      key: const Key('dxf-banner'),
      color: theme.colorScheme.secondaryContainer,
      child: Padding(
        padding: const EdgeInsets.fromLTRB(16, 2, 4, 2),
        child: Row(
          children: [
            Icon(Icons.info_outline, size: 20, color: theme.colorScheme.onSecondaryContainer),
            const SizedBox(width: 12),
            Expanded(
              child: Text(
                r.keptCount + r.leftOutCount > 0
                    ? l.dxfImportSummary(r.keptCount, r.leftOutCount, session.importFormat).trim()
                    : l.dxfImportChanged(session.importFormat),
                style: theme.textTheme.bodyMedium?.copyWith(color: theme.colorScheme.onSecondaryContainer),
              ),
            ),
            TextButton(
              onPressed: () => unawaited(showDxfReport(context, r, imported: true, format: session.importFormat)),
              child: Text(l.details),
            ),
            IconButton(
              tooltip: l.dismiss,
              icon: const Icon(Icons.close, size: 20),
              onPressed: session.dismissImportReport,
            ),
          ],
        ),
      ),
    );
  }
}

/// Lists what an import or export converted, kept and left out.
Future<void> showDxfReport(BuildContext context, DxfReport r, {required bool imported, String format = 'DXF'}) {
  final l = AppLocalizations.of(context);
  final theme = Theme.of(context);
  Widget section(String title, String explanation, Map<String, int> counts) => Column(
    crossAxisAlignment: CrossAxisAlignment.start,
    children: [
      const SizedBox(height: 12),
      Text(title, style: theme.textTheme.titleSmall),
      Text(explanation, style: theme.textTheme.bodySmall),
      for (final e in counts.entries) Text('${e.key}: ${e.value}'),
    ],
  );
  return showDialog<void>(
    context: context,
    builder: (context) => AlertDialog(
      title: Text(imported ? l.dxfImportTitle(format) : l.dxfExportTitle(format)),
      content: SingleChildScrollView(
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          mainAxisSize: MainAxisSize.min,
          children: [
            Text(l.dxfVersionLine(drawingVersionName(r.version))),
            Text(imported ? l.dxfConvertedImport(r.converted) : l.dxfConvertedExport(r.converted)),
            if (r.kept.isNotEmpty) section(l.dxfKeptTitle, l.dxfKeptExplanation, r.kept),
            if (r.leftOut.isNotEmpty)
              section(imported ? l.dxfLeftOutImport : l.dxfLeftOutExport, l.dxfLeftOutExplanation, r.leftOut),
            if (r.notes.isNotEmpty) ...[const SizedBox(height: 12), for (final n in r.notes) Text(n)],
          ],
        ),
      ),
      actions: [TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.ok))],
    ),
  );
}

/// Asks for a DWG version, exports through libdxfrw's DWG writer (experimental), and reports
/// what was written and left out.
Future<void> exportDwg(BuildContext context, Workspace ws, DocumentSession s) async {
  final l = AppLocalizations.of(context);
  final version = await showDialog<String>(
    context: context,
    builder: (context) => SimpleDialog(
      title: Text(l.dwgExportVersion),
      children: [
        Padding(
          padding: const EdgeInsets.fromLTRB(24, 0, 24, 8),
          child: Text(l.dwgExportNote, style: Theme.of(context).textTheme.bodySmall),
        ),
        for (final e in dwgVersions.entries)
          SimpleDialogOption(
            key: Key('dwg-version-${e.key}'),
            onPressed: () => Navigator.of(context).pop(e.key),
            child: Text(e.key == 'AC1027' ? l.dxfRecommended(e.value) : e.value),
          ),
      ],
    ),
  );
  if (version == null || !context.mounted) return;
  try {
    final report = await ws.exportDwg(s, version, l.saving);
    if (report == null || !context.mounted) return;
    // The report always has the "experimental" note: show it only if something else is in it.
    if (report.leftOut.isNotEmpty || report.notes.length > 1) {
      await showDxfReport(context, report, imported: false, format: 'DWG');
    } else {
      ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(l.dwgExported)));
    }
  } on Object catch (e) {
    if (context.mounted) showError(context, e);
  }
}

/// Asks for a DXF version, exports, and reports anything that wasn't written.
Future<void> exportDxf(BuildContext context, Workspace ws, DocumentSession s) =>
    _exportDxf(context, (version, l) => ws.exportDxf(s, version, l.saving), AppLocalizations.of(context).dxfExported);

/// The same with what is drawn on [sketch] only.
Future<void> exportSketchDxf(BuildContext context, Workspace ws, DocumentSession s, int sketch) async {
  final AiocadDocument drawing;
  try {
    drawing = s.document.sketchAsDrawing(sketch);
  } on AiocadCoreException catch (e) {
    showError(context, e);
    return;
  }
  try {
    await _exportDxf(
      context,
      (version, l) => ws.exportDxf(s, version, l.saving, drawing: drawing, title: s.nameOf(sketch)),
      AppLocalizations.of(context).sketchDxfExported,
    );
  } finally {
    drawing.dispose();
  }
}

Future<void> _exportDxf(
  BuildContext context,
  Future<DxfReport?> Function(String version, AppLocalizations l) export,
  String done,
) async {
  final l = AppLocalizations.of(context);
  final version = await showDialog<String>(
    context: context,
    builder: (context) => SimpleDialog(
      title: Text(l.dxfExportVersion),
      children: [
        for (final e in dxfVersions.entries)
          SimpleDialogOption(
            key: Key('dxf-version-${e.key}'),
            onPressed: () => Navigator.of(context).pop(e.key),
            child: Text(e.key == 'AC1027' ? l.dxfRecommended(e.value) : e.value),
          ),
      ],
    ),
  );
  if (version == null || !context.mounted) return;
  try {
    final report = await export(version, l);
    if (report == null || !context.mounted) return;
    if (report.leftOut.isNotEmpty || report.notes.isNotEmpty) {
      await showDxfReport(context, report, imported: false);
    } else {
      ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(done)));
    }
  } on Object catch (e) {
    if (context.mounted) showError(context, e);
  }
}
