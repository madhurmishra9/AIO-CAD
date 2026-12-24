// SPDX-License-Identifier: GPL-3.0-or-later
// A page as PDF (M3), SVG or PNG (M8): the options beside a preview of the page, then the file.
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/workspace.dart';
import 'dialogs.dart';

/// Scales offered, 1:50 and 1:100 first; 0 is "fit to page".
const pdfScales = <double>[50, 100, 0, 1, 2, 5, 10, 20, 25, 200, 250, 500, 1000];

/// What the export dialog was closed with: options to export with, or to go on with once a window
/// has been picked in the drawing.
typedef PdfChoice = ({PdfOptions options, bool pickWindow});

/// Shows the export dialog for [s] and writes the file the user asks for. [pickWindow] lets them
/// pick a window in the drawing, while the dialog is away; null ends the export.
Future<void> exportPage(
  BuildContext context,
  Workspace ws,
  DocumentSession s,
  AiocadViewportController viewport,
  PageFormat format, {
  required Future<({PdfBox? window})?> Function() pickWindow,
}) async {
  final l = AppLocalizations.of(context);
  final view = viewport.view2d.value;
  final currentView = view.active && view.width > 0
      ? PdfBox(
          view.cx - view.width * view.mmPerPixel / 2,
          view.cy - view.height * view.mmPerPixel / 2,
          view.cx + view.width * view.mmPerPixel / 2,
          view.cy + view.height * view.mmPerPixel / 2,
        )
      : null;
  PdfOptions? options;
  while (true) {
    if (!context.mounted) return;
    final choice = await showDialog<PdfChoice>(
      context: context,
      builder: (context) => PdfExportDialog(session: s, format: format, currentView: currentView, initial: options),
    );
    if (choice == null) return;
    options = choice.options;
    if (!choice.pickWindow) break;
    final picked = await pickWindow();
    if (picked == null) return;
    if (picked.window case final window?) options = options.copyWith(window: () => window, clip: true);
  }
  if (!context.mounted) return;
  try {
    final layout = await ws.exportPdf(s, options, l.saving);
    if (layout == null || !context.mounted) return;
    ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(
          layout.pages > 1 && format == PageFormat.pdf
              ? l.pdfPagesExported(layout.pages, scaleLabel(layout.scale))
              : l.pageExported(format.name.toUpperCase(), scaleLabel(layout.scale)),
        )));
  } on Object catch (e) {
    if (context.mounted) showError(context, e);
  }
}

/// The 3D view as it is on the screen.
Future<void> exportPicture(BuildContext context, Workspace ws, DocumentSession s, AiocadViewportController viewport) async {
  final l = AppLocalizations.of(context);
  try {
    if (!await ws.exportPicture(s, viewport) || !context.mounted) return;
    ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(l.pictureExported)));
  } on Object catch (e) {
    if (context.mounted) showError(context, e);
  }
}

/// The sheets as a PDF, a page each: all of them, or the one that shows. Other formats hold one.
Future<void> exportSheets(BuildContext context, Workspace ws, DocumentSession s, PageFormat format) async {
  final l = AppLocalizations.of(context);
  final sheets = s.document.list('sheet');
  final count = sheets.length, single = format != PageFormat.pdf;
  var all = !single, monochrome = false, sheet = s.sheet != 0 ? s.sheet : sheets.first, dpi = 300;
  final go = await showDialog<bool>(
    context: context,
    builder: (context) => StatefulBuilder(
      builder: (context, setState) => AlertDialog(
        title: Text(l.exportAs(format.name.toUpperCase())),
        scrollable: true,
        content: Column(
          mainAxisSize: MainAxisSize.min,
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            if (single && count > 1)
              DropdownButtonFormField<int>(
                key: const Key('pdf-sheet'),
                isExpanded: true,
                initialValue: sheet,
                decoration: InputDecoration(labelText: l.pdfSheet),
                items: [for (final id in sheets) DropdownMenuItem(value: id, child: Text(s.nameOf(id)))],
                onChanged: (v) => setState(() => sheet = v!),
              ),
            if (format == PageFormat.png) DpiField(value: dpi, onChanged: (v) => setState(() => dpi = v)),
            if (!single && s.sheet != 0 && count > 1)
              SegmentedButton<bool>(
                key: const Key('pdf-sheets'),
                segments: [
                  ButtonSegment(value: true, label: Text(l.pdfAllSheets(count))),
                  ButtonSegment(value: false, label: Text(l.pdfThisSheet)),
                ],
                selected: {all},
                onSelectionChanged: (v) => setState(() => all = v.first),
              ),
            SwitchListTile(
              key: const Key('pdf-monochrome'),
              contentPadding: EdgeInsets.zero,
              title: Text(l.pdfMonochrome),
              value: monochrome,
              onChanged: (v) => setState(() => monochrome = v),
            ),
            if (!single) Text(l.pdfActualSize, style: Theme.of(context).textTheme.bodySmall),
          ],
        ),
        actions: [
          TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
          FilledButton(
            key: const Key('pdf-export'),
            onPressed: () => Navigator.of(context).pop(true),
            child: Text(l.pdfExport),
          ),
        ],
      ),
    ),
  );
  if (go != true) return;
  try {
    final pages = await ws.exportSheetsPdf(
      s,
      l.saving,
      sheets: all ? const [] : [sheet],
      monochrome: monochrome,
      format: format,
      dpi: dpi,
    );
    if (pages == null || !context.mounted) return;
    ScaffoldMessenger.of(context).showSnackBar(SnackBar(content: Text(single ? l.sheetExported(s.nameOf(sheet), format.name.toUpperCase()) : l.pdfSheetsExported(pages))));
  } on Object catch (e) {
    if (context.mounted) showError(context, e);
  }
}

/// Dots per inch of a PNG.
class DpiField extends StatelessWidget {
  const DpiField({super.key, required this.value, required this.onChanged});
  final int value;
  final ValueChanged<int> onChanged;

  @override
  Widget build(BuildContext context) => DropdownButtonFormField<int>(
    key: const Key('pdf-dpi'),
    isExpanded: true,
    initialValue: value,
    decoration: InputDecoration(labelText: AppLocalizations.of(context).pdfDpi),
    items: [for (final d in const [72, 96, 150, 300, 600]) DropdownMenuItem(value: d, child: Text('$d'))],
    onChanged: (v) => onChanged(v!),
  );
}

String scaleLabel(double s) => s == s.roundToDouble() ? '1:${s.round()}' : '1:${s.toStringAsFixed(1)}';

String _today() {
  final d = DateTime.now();
  String two(int n) => n.toString().padLeft(2, '0');
  return '${d.year}-${two(d.month)}-${two(d.day)}';
}

enum _Area { extents, view, window }

class PdfExportDialog extends StatefulWidget {
  const PdfExportDialog({super.key, required this.session, this.format = PageFormat.pdf, this.currentView, this.initial});
  final PageFormat format;
  final DocumentSession session;
  final PdfOptions? initial; // from before a window was picked
  final PdfBox? currentView; // the 2D view's visible area, model mm

  @override
  State<PdfExportDialog> createState() => PdfExportDialogState();
}

class PdfExportDialogState extends State<PdfExportDialog> {
  late PdfOptions options;
  PdfPreview? preview;
  String? error;
  bool loading = false;
  int _request = 0;
  Timer? _debounce;

  /// The window picked in the drawing.
  late final PdfBox? _window = widget.initial?.clip ?? false ? widget.initial!.window : null;

  bool get _plan => widget.session.mode == WorkMode.plan;

  @override
  void initState() {
    super.initState();
    // Plans print at 1:100 in black and grey; other drawings fit the page in colour.
    options =
        widget.initial ??
        PdfOptions(
          scale: _plan ? 100 : 0,
          monochrome: _plan,
          title: widget.session.title,
          date: _today(),
          floor: widget.session.floor,
          format: widget.format,
        );
    // A picture is mostly put into something else: without a frame, as large as it is.
    if (widget.initial == null && widget.format != PageFormat.pdf) options = _cut(options);
    _refresh();
  }

  @override
  void dispose() {
    _debounce?.cancel();
    super.dispose();
  }

  /// [o] on paper as large as the drawing, at the first usual scale that doesn't make it larger than A3.
  PdfOptions _cut(PdfOptions o) {
    double scale = 1;
    try {
      final fit = widget.session.document.pdfLayout(o.copyWith(paper: 'A3', scale: 0, tiles: false)).scale;
      final usual = [...pdfScales.where((s) => s > 0)]..sort();
      scale = usual.firstWhere((s) => s >= fit, orElse: () => (fit / 1000).ceil() * 1000);
    } on AiocadCoreException {
      // Its message comes with the preview.
    }
    return o.copyWith(paper: paperOfDrawing, scale: scale, margin: 5, tiles: false);
  }

  void _setPaper(String paper) => _set(
    paper == paperOfDrawing
        ? _cut(options)
        : options.copyWith(paper: paper, margin: 10, scale: options.paper == paperOfDrawing ? (_plan ? 100 : 0) : null),
  );

  void _set(PdfOptions o) {
    setState(() => options = o);
    _debounce?.cancel();
    _debounce = Timer(const Duration(milliseconds: 250), _refresh);
  }

  Future<void> _refresh() async {
    final request = ++_request;
    setState(() => loading = true);
    try {
      final p = await widget.session.document.pdfPreview(options, 900).result;
      if (!mounted || request != _request) return;
      setState(() {
        preview = p;
        error = null;
        loading = false;
      });
    } on Object catch (e) {
      if (!mounted || request != _request) return;
      setState(() {
        error = e is AiocadCoreException ? e.message : e.toString();
        loading = false;
      });
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final narrow = MediaQuery.sizeOf(context).width < 720;
    final cut = options.paper == paperOfDrawing;
    final controls = ListView(
      key: const Key('pdf-options'),
      shrinkWrap: narrow,
      padding: const EdgeInsets.all(16),
      children: [
        if (widget.session.document.floors case final floors when floors.length > 1) ...[
          DropdownButtonFormField<int>(
            key: const Key('pdf-floor'),
            isExpanded: true,
            initialValue: options.floor,
            decoration: InputDecoration(labelText: l.floorShown),
            items: [for (final f in floors) DropdownMenuItem(value: f.id, child: Text(f.name))],
            onChanged: (v) => _set(options.copyWith(floor: v)),
          ),
          const SizedBox(height: 12),
        ],
        DropdownButtonFormField<String>(
          key: const Key('pdf-paper'),
          isExpanded: true,
          initialValue: options.paper,
          decoration: InputDecoration(labelText: l.pdfPaper),
          items: [
            DropdownMenuItem(value: paperOfDrawing, child: Text(l.pdfPaperOfDrawing, overflow: TextOverflow.ellipsis)),
            for (final p in pdfPapers) DropdownMenuItem(value: p, child: Text(p)),
          ],
          onChanged: (v) => _setPaper(v!),
        ),
        const SizedBox(height: 12),
        if (!cut) SegmentedButton<bool>(
          key: const Key('pdf-orientation'),
          segments: [
            ButtonSegment(value: false, label: Text(l.pdfPortrait), icon: const Icon(Icons.crop_portrait)),
            ButtonSegment(value: true, label: Text(l.pdfLandscape), icon: const Icon(Icons.crop_landscape)),
          ],
          selected: {options.landscape},
          onSelectionChanged: (v) => _set(options.copyWith(landscape: v.first)),
        ),
        const SizedBox(height: 12),
        DropdownButtonFormField<double>(
          key: const Key('pdf-scale'),
          isExpanded: true,
          initialValue: options.scale,
          decoration: InputDecoration(labelText: l.pdfScale),
          items: [
            for (final s in {...pdfScales, options.scale})
              if (s > 0 || (!cut && !options.tiles))
                DropdownMenuItem(value: s, child: Text(s == 0 ? l.pdfFit : scaleLabel(s))),
          ],
          onChanged: (v) => _set(options.copyWith(scale: v)),
        ),
        const SizedBox(height: 12),
        DropdownButtonFormField<_Area>(
          key: const Key('pdf-window'),
          isExpanded: true,
          initialValue: options.window == null
              ? _Area.extents
              : options.clip
              ? _Area.window
              : _Area.view,
          decoration: InputDecoration(labelText: l.pdfArea),
          items: [
            DropdownMenuItem(value: _Area.extents, child: Text(l.pdfExtents, overflow: TextOverflow.ellipsis)),
            if (widget.currentView != null || (options.window != null && !options.clip))
              DropdownMenuItem(value: _Area.view, child: Text(l.pdfCurrentView, overflow: TextOverflow.ellipsis)),
            if (_window != null)
              DropdownMenuItem(value: _Area.window, child: Text(l.pdfWindow, overflow: TextOverflow.ellipsis)),
          ],
          onChanged: (v) => _set(
            options.copyWith(
              window: () => switch (v) {
                _Area.view => widget.currentView ?? options.window,
                _Area.window => _window,
                _ => null,
              },
              clip: v == _Area.window,
            ),
          ),
        ),
        const SizedBox(height: 8),
        Align(
          alignment: AlignmentDirectional.centerStart,
          child: TextButton.icon(
            key: const Key('pdf-pick-window'),
            icon: const Icon(Icons.highlight_alt),
            label: Text(l.pdfPickWindow),
            onPressed: () => Navigator.of(context).pop<PdfChoice>((options: options, pickWindow: true)),
          ),
        ),
        SwitchListTile(
          key: const Key('pdf-monochrome'),
          contentPadding: EdgeInsets.zero,
          title: Text(l.pdfMonochrome),
          value: options.monochrome,
          onChanged: (v) => _set(options.copyWith(monochrome: v)),
        ),
        if (widget.format == PageFormat.png) ...[
          DpiField(value: options.dpi, onChanged: (v) => _set(options.copyWith(dpi: v))),
          const SizedBox(height: 8),
        ],
        if (widget.format == PageFormat.pdf && !cut)
          SwitchListTile(
            key: const Key('pdf-tiles'),
            contentPadding: EdgeInsets.zero,
            title: Text(l.pdfTiles),
            subtitle: Text(l.pdfTilesHint),
            value: options.tiles,
            onChanged: options.scale == 0 ? null : (v) => _set(options.copyWith(tiles: v, page: 0)),
          ),
        if (_plan && !cut && !options.tiles)
          SwitchListTile(
            key: const Key('pdf-schedule'),
            contentPadding: EdgeInsets.zero,
            title: Text(l.pdfSchedule),
            value: options.schedule,
            onChanged: (v) => _set(options.copyWith(schedule: v)),
          ),
        if (!cut) TextFormField(
          key: const Key('pdf-title'),
          initialValue: options.title,
          decoration: InputDecoration(labelText: l.pdfTitle),
          onChanged: (v) => _set(options.copyWith(title: v)),
        ),
      ],
    );
    final page = _Preview(preview: preview, loading: loading, error: error);
    final actions = [
      TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
      FilledButton(
        key: const Key('pdf-export'),
        onPressed: error == null && preview != null && !preview!.layout.empty
            ? () => Navigator.of(context).pop<PdfChoice>((options: options, pickWindow: false))
            : null,
        child: Text(l.pdfExport),
      ),
    ];
    final scale = preview == null || preview!.layout.empty
        ? ''
        : '${cut ? l.pdfSize(preview!.layout.width.round(), preview!.layout.height.round()) : options.paper} · ${scaleLabel(preview!.layout.scale)}';
    // Of several pages: which one shows.
    final pages = preview?.layout.pages ?? 1;
    final summary = Row(
      mainAxisSize: MainAxisSize.min,
      children: [
        Text(scale, key: const Key('pdf-summary')),
        if (pages > 1) ...[
          IconButton(
            key: const Key('pdf-previous'),
            tooltip: l.pdfPreviousPage,
            icon: const Icon(Icons.chevron_left),
            onPressed: preview!.layout.page > 0 ? () => _set(options.copyWith(page: preview!.layout.page - 1)) : null,
          ),
          Text(l.pdfPageOf(preview!.layout.page + 1, pages), key: const Key('pdf-page')),
          IconButton(
            key: const Key('pdf-next'),
            tooltip: l.pdfNextPage,
            icon: const Icon(Icons.chevron_right),
            onPressed: preview!.layout.page + 1 < pages ? () => _set(options.copyWith(page: preview!.layout.page + 1)) : null,
          ),
        ],
      ],
    );
    if (narrow) {
      return Dialog.fullscreen(
        child: Scaffold(
          appBar: AppBar(
            title: Text(l.exportAs(widget.format.name.toUpperCase())),
            leading: IconButton(
              tooltip: l.cancel,
              icon: const Icon(Icons.close),
              onPressed: () => Navigator.of(context).pop(),
            ),
            actions: [actions[1], const SizedBox(width: 8)],
          ),
          body: Column(
            children: [
              Expanded(
                child: Padding(padding: const EdgeInsets.all(12), child: page),
              ),
              summary,
              Expanded(child: controls),
            ],
          ),
        ),
      );
    }
    return Dialog(
      child: ConstrainedBox(
        constraints: const BoxConstraints(maxWidth: 1000, maxHeight: 680),
        child: Padding(
          padding: const EdgeInsets.all(16),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.stretch,
            children: [
              Text(l.exportAs(widget.format.name.toUpperCase()), style: Theme.of(context).textTheme.titleLarge),
              const SizedBox(height: 8),
              Expanded(
                child: Row(
                  crossAxisAlignment: CrossAxisAlignment.stretch,
                  children: [
                    Expanded(flex: 3, child: page),
                    SizedBox(width: 300, child: controls),
                  ],
                ),
              ),
              Row(
                children: [
                  summary,
                  const Spacer(),
                  ...actions,
                ],
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _Preview extends StatelessWidget {
  const _Preview({required this.preview, required this.loading, required this.error});
  final PdfPreview? preview;
  final bool loading;
  final String? error;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final p = preview;
    Widget body;
    if (error != null) {
      body = Center(
        child: Text(error!, key: const Key('pdf-error'), textAlign: TextAlign.center),
      );
    } else if (p == null) {
      body = const Center(child: CircularProgressIndicator());
    } else {
      body = Center(
        child: AspectRatio(
          aspectRatio: p.layout.width / p.layout.height,
          child: DecoratedBox(
            decoration: BoxDecoration(
              boxShadow: const [BoxShadow(blurRadius: 6, color: Color(0x40000000))],
              color: const Color(0xFFFFFFFF),
            ),
            child: Semantics(
              label: l.pdfPreview,
              image: true,
              child: Image.memory(p.png, key: const Key('pdf-preview'), gaplessPlayback: true, fit: BoxFit.contain),
            ),
          ),
        ),
      );
    }
    return Stack(
      children: [
        Positioned.fill(child: body),
        if (p != null && p.layout.empty) Center(child: Text(l.pdfNothing, key: const Key('pdf-empty'))),
        if (loading && p != null)
          const Positioned(
            top: 8,
            right: 8,
            child: SizedBox.square(dimension: 20, child: CircularProgressIndicator(strokeWidth: 2)),
          ),
      ],
    );
  }
}
