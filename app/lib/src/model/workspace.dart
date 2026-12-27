// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/foundation.dart';
import 'package:path/path.dart' as p;

import '../../l10n/app_localizations.dart';
import '../draft/link_tool.dart';
import '../services/app_services.dart';
import '../services/file_dialogs.dart';
import '../services/recent_files.dart';
import '../services/recovery_store.dart';
import 'session.dart';

/// Shows a long engine job to the user (progress and cancel after a short delay) and returns
/// its result. The default just waits.
typedef JobPresenter = Future<T> Function<T>(AiocadJob<T> job, String label);

/// Asks what to import of a file called `name`, with sizes in `units`. Null: nothing.
typedef ModelChooser = Future<ModelChoice?> Function(ModelFile file, String name, String units);

Future<T> _waitForJob<T>(AiocadJob<T> job, String label) => job.result;

/// The open documents, the start screen's lists, saving, autosave and crash recovery.
class Workspace extends ChangeNotifier {
  Workspace(this.services);

  final AppServices services;
  JobPresenter presentJob = _waitForJob;
  ModelChooser chooseModel = (_, _, _) async => const ModelChoice();

  /// The undo step of opening a document rolled back.
  String rollbackLabel = 'Move rollback bar';

  final List<DocumentSession> sessions = [];
  DocumentSession? _active;
  bool _showingHome = false;
  List<RecentFile> recent = const [];
  List<RecoveryEntry> recoveries = const [];
  List<File> deviceDocuments = const [];
  Timer? _autosaveTimer;
  Future<void>? _autosaving;
  int _untitled = 0;
  bool _disposed = false;

  AiocadCore get core {
    final c = services.core;
    if (c == null) throw StateError('engine not loaded');
    return c;
  }

  DocumentSession? get active => _active;

  /// What was copied or cut last (ADR-028), for every drawing that is open. The one before may still be
  /// about to be pasted, so it is left to the garbage collector.
  AiocadDocument? get clipboard => _clipboard;
  AiocadDocument? _clipboard;
  set clipboard(AiocadDocument? d) {
    _clipboard = d;
    notifyListeners();
  }

  /// The start screen is shown when nothing is open, or when asked for.
  bool get showingHome => _showingHome || _active == null;

  void showHome() {
    _showingHome = true;
    unawaited(refreshLists());
    notifyListeners();
  }

  void activate(DocumentSession s) {
    _active = s;
    _showingHome = false;
    notifyListeners();
  }

  void _notify() {
    if (!_disposed) notifyListeners();
  }

  /// Loads the start screen's lists and starts autosave.
  Future<void> init() async {
    await refreshLists();
    _autosaveTimer = Timer.periodic(services.autosaveInterval, (_) => unawaited(autosaveAll()));
  }

  Future<void> refreshLists() async {
    recent = services.recent.load();
    recoveries = await services.recovery.pending(openKeys: {for (final s in sessions) s.recoveryKey});
    if (services.dialogs.savesInAppStorage) {
      final dir = services.documentsDir;
      deviceDocuments = !dir.existsSync()
          ? const []
          : (dir.listSync().whereType<File>().where((f) => p.extension(f.path) == '.$aiocadExtension').toList()
              ..sort((a, b) => b.lastModifiedSync().compareTo(a.lastModifiedSync())));
    }
    _notify();
  }

  /// [unfinished]: building its solids ended the app, so nothing is built until the user moves the
  /// rollback bar.
  DocumentSession _add(DocumentSession s, {bool unfinished = false}) {
    services.log.add('a document of ${s.document.list().length} objects, ${s.mode.name}'); // not its name
    if (unfinished && s.document.steps.isNotEmpty) {
      s.edit(rollbackLabel, () => s.document.rollTo(s.document.steps.first));
      s.unfinishedBuild = true;
    }
    _guard(s);
    s.pickFont = services.dialogs.pickFont;
    sessions.add(s);
    s.addListener(_notify);
    activate(s);
    return s;
  }

  /// So that the next start knows it if building this document's solids ends the app.
  void _guard(DocumentSession s) {
    try {
      s.document.guardBuilds(services.recovery.buildGuard(s.recoveryKey, title: s.title, originalPath: s.path));
    } on FileSystemException catch (e) {
      debugPrint('AIO-CAD: no guard for "${s.title}": $e');
    }
  }

  DocumentSession newDocument(String Function(int n) untitledTitle) {
    _untitled += 1;
    return _add(DocumentSession(document: AiocadDocument.create(core), title: untitledTitle(_untitled)));
  }

  /// Opens a file, or switches to it if it is already open.
  Future<DocumentSession?> openPath(String path, AppLocalizations l) async {
    final loadingLabel = l.opening;
    if (isDrawingName(path)) return importDrawing(p.basename(path), loadingLabel, path: path);
    if (ModelFile.formatOf(path) != null) return openModel(p.basename(path), l, path: path);
    final absolute = p.absolute(path);
    for (final s in sessions) {
      if (s.path == absolute) {
        activate(s);
        return s;
      }
    }
    final doc = await presentJob(AiocadDocument.load(core, absolute), loadingLabel);
    await services.recent.add(absolute);
    recent = services.recent.load();
    return _add(
      DocumentSession(document: doc, title: p.basenameWithoutExtension(absolute), path: absolute),
      unfinished: recoveries.any((r) => r.unfinished && r.originalPath == absolute),
    );
  }

  /// Opens a copy of a file the platform handed over as bytes (mobile import). It has no path:
  /// saving puts it into the app's documents.
  Future<DocumentSession> openBytes(String name, Uint8List bytes, String loadingLabel) async {
    final doc = await presentJob(AiocadDocument.loadBytes(core, bytes), loadingLabel);
    return _add(DocumentSession(document: doc, title: p.basenameWithoutExtension(name)));
  }

  /// Imports a DXF or DWG file ([name]'s extension says which; from [path], or [bytes] the
  /// platform handed over) as a new, unsaved document named after it: saving asks where to put
  /// the .aiocad file, so the DXF or DWG is never overwritten.
  ///
  /// Open documents are autosaved first: if a malformed file crashed the reader, only the file
  /// being opened would be lost, never unsaved work (M3 plan, DWG robustness).
  Future<DocumentSession> importDrawing(String name, String loadingLabel, {String? path, Uint8List? bytes}) async {
    assert((path == null) != (bytes == null));
    await autosaveAll();
    final dwg = isDwgName(name);
    final job = switch ((dwg, path)) {
      (true, final String path) => AiocadDocument.importDwg(core, p.absolute(path)),
      (true, null) => AiocadDocument.importDwgBytes(core, bytes!),
      (false, final String path) => AiocadDocument.importDxf(core, p.absolute(path)),
      (false, null) => AiocadDocument.importDxfBytes(core, bytes!),
    };
    final r = await presentJob(job, loadingLabel);
    return _add(
      DocumentSession(
        document: r.document,
        title: p.basenameWithoutExtension(name),
        importReport: r.report.hasNotice ? r.report : null,
        importFormat: dwg ? 'DWG' : 'DXF',
      ),
    );
  }

  /// Reads a 3D file and adds what the user chooses of it to [s]: its solids as bodies, or its mesh; of
  /// another document, its parts with all their steps.
  /// What was added is selected. False if the user cancelled. Autosaved first, as when importing a
  /// drawing.
  Future<bool> importModel(DocumentSession s, String name, AppLocalizations l, {String? path, Uint8List? bytes}) async {
    final format = p.extension(name).toLowerCase() == '.$aiocadExtension' ? 'aiocad' : ModelFile.formatOf(name);
    if (format == null) throw StateError(l.importUnknown(name));
    await autosaveAll();
    final file = await presentJob(ModelFile.read(core, path: path, bytes: bytes, format: format, name: name), l.importReading);
    try {
      final choice = await chooseModel(file, name, s.units);
      if (choice == null || s.document.isDisposed) return false;
      s.addModel(l.opImport(name), file, choice, l.importUnnamedPart);
      return true;
    } finally {
      file.dispose();
    }
  }

  /// Opens a 3D file as a new, unsaved document named after it. Null if the user cancelled.
  Future<DocumentSession?> openModel(String name, AppLocalizations l, {String? path, Uint8List? bytes}) async {
    final s = DocumentSession(document: AiocadDocument.create(core), title: p.basenameWithoutExtension(name));
    var used = false;
    try {
      used = await importModel(s, name, l, path: path, bytes: bytes);
    } finally {
      if (!used) s.dispose();
    }
    return used ? _add(s) : null;
  }

  /// Reads a drawing for [s] to link to: from [path], or a file the user picks (null: cancelled).
  /// A file that has moved along with this drawing is found beside it. Throws [StateError] with the
  /// reason if there is no such file, or it is this one.
  Future<LinkedFile?> readLink(DocumentSession s, String? path, AppLocalizations l) async {
    final PickedDocument? picked;
    if (path == null) {
      picked = await services.dialogs.pickDocument();
      if (picked == null) return null;
    } else {
      final beside = s.path == null ? null : p.join(p.dirname(s.path!), p.basename(path));
      final found = [path, ?beside].where((f) => p.isAbsolute(f) && File(f).existsSync()).firstOrNull;
      if (found == null) throw StateError(l.linkNotFound(path));
      picked = PickedDocument(name: p.basename(found), path: found);
    }
    final from = picked.path == null ? null : p.absolute(picked.path!);
    if (from != null && s.path != null && p.equals(from, s.path!)) throw StateError(l.linkItself);
    final Uint8List bytes;
    try {
      bytes = picked.bytes ?? await File(from!).readAsBytes();
    } on FileSystemException catch (e) {
      throw StateError(e.message);
    }
    final AiocadDocument document;
    var partial = false;
    if (isDrawingName(picked.name)) {
      await autosaveAll(); // as when importing one
      final job = isDwgName(picked.name)
          ? AiocadDocument.importDwgBytes(core, bytes)
          : from != null
          ? AiocadDocument.importDxf(core, from) // its pictures are beside it
          : AiocadDocument.importDxfBytes(core, bytes);
      final r = await presentJob(job, l.opening);
      document = r.document;
      partial = r.report.hasNotice;
    } else {
      document = await presentJob(AiocadDocument.loadBytes(core, bytes), l.opening);
    }
    return LinkedFile(
      name: p.basenameWithoutExtension(picked.name),
      path: from ?? picked.name,
      stamp: core.checksum(bytes),
      document: document,
      partial: partial,
    );
  }

  /// A file the OS asked the app to open ([OpenedFiles]). A private copy (Android, iOS) opens
  /// like Import…, as a document with no path, and is deleted once read; a file opened in place
  /// (macOS) opens like Open….
  Future<DocumentSession?> openFromOs(OpenedFile f, AppLocalizations l) async {
    final loadingLabel = l.opening;
    final path = f.path;
    if (path == null) throw FileSystemException(f.error ?? 'no data', f.name);
    if (!f.isCopy) return openPath(path, l);
    try {
      if (isDrawingName(f.name)) return await importDrawing(f.name, loadingLabel, path: path);
      if (ModelFile.formatOf(f.name) != null) return await openModel(f.name, l, path: path);
      final doc = await presentJob(AiocadDocument.load(core, p.absolute(path)), loadingLabel);
      return _add(DocumentSession(document: doc, title: p.basenameWithoutExtension(f.name)));
    } finally {
      // The copy is alone in a folder of its own: remove both, but never more than that.
      try {
        await File(path).delete();
        await Directory(p.dirname(path)).delete();
      } on FileSystemException catch (_) {}
    }
  }

  /// "Export as drawing" (Plan to Draft): the plan as ordinary drawing entities, in a new
  /// unsaved document named after this one. It opens in Draft mode.
  DocumentSession exportAsDrawing(DocumentSession s, String title) =>
      _add(DocumentSession(document: s.document.asDrawing(), title: title));

  /// A page as PDF, SVG or PNG: the core writes a temporary file, the platform dialog saves its bytes.
  /// Null if the user cancelled the dialog; else the layout (with the scale used).
  Future<PdfLayout?> exportPdf(DocumentSession s, PdfOptions o, String savingLabel) async {
    final dir = await Directory.systemTemp.createTemp('aiocad_pdf');
    try {
      final tmp = p.join(dir.path, 'export.${o.format.name}');
      final layout = await presentJob(s.document.exportPdf(tmp, o), savingLabel);
      final saved = await services.dialogs.exportFile(withExtension(s.title, o.format.name), await File(tmp).readAsBytes());
      return saved ? layout : null;
    } finally {
      await dir.delete(recursive: true);
    }
  }

  /// As [exportPdf], of sheets (all of them, if none are given). How many pages it has.
  Future<int?> exportSheetsPdf(DocumentSession s, String savingLabel, {List<int> sheets = const [], bool monochrome = false, PageFormat format = PageFormat.pdf, int dpi = 300}) async {
    final dir = await Directory.systemTemp.createTemp('aiocad_pdf');
    try {
      final tmp = p.join(dir.path, 'export.${format.name}');
      final pages = await presentJob(
        s.document.exportSheetsPdf(tmp, sheets: sheets, monochrome: monochrome, title: s.title, format: format, dpi: dpi),
        savingLabel,
      );
      final saved = await services.dialogs.exportFile(withExtension(sheets.length == 1 ? '${s.title} - ${s.nameOf(sheets.single)}' : s.title, format.name), await File(tmp).readAsBytes());
      return saved ? pages : null;
    } finally {
      await dir.delete(recursive: true);
    }
  }

  /// The solids, or the parts of the assembly that shows. Null if the user cancelled the dialog.
  Future<PartExport?> exportPart(
    DocumentSession s,
    SolidFormat format,
    String savingLabel, {
    StlFineness fineness = StlFineness.normal,
    List<int> bodies = const [],
  }) async {
    final extension = format.extension;
    final title = s.assembly == 0 ? s.title : s.nameOf(s.assembly);
    final dir = await Directory.systemTemp.createTemp('aiocad_part');
    try {
      final tmp = p.join(dir.path, 'export.$extension');
      final report = await presentJob(
        s.document.exportSolids(tmp, format, fineness: fineness, title: title, bodies: bodies, assembly: s.assembly),
        savingLabel,
      );
      final saved = await services.dialogs.exportFile(withExtension(title, extension), await File(tmp).readAsBytes());
      return saved ? report : null;
    } finally {
      await dir.delete(recursive: true);
    }
  }

  /// What [viewport] shows, as a PNG. False if the user cancelled the dialog.
  Future<bool> exportPicture(DocumentSession s, AiocadViewportController viewport) async =>
      services.dialogs.exportFile(withExtension(s.title, 'png'), await viewport.picture());

  /// "Export as DWG (experimental)": as [exportDxf], through libdxfrw's DWG writer.
  Future<DxfReport?> exportDwg(DocumentSession s, String version, String savingLabel) async {
    final dir = await Directory.systemTemp.createTemp('aiocad_dwg');
    try {
      final tmp = p.join(dir.path, 'export.dwg');
      final report = await presentJob(s.document.exportDwg(tmp, version: version), savingLabel);
      final saved = await services.dialogs.exportFile(
        withExtension(s.title, dwgExtension),
        await File(tmp).readAsBytes(),
      );
      return saved ? report : null;
    } finally {
      await dir.delete(recursive: true);
    }
  }

  /// "Export as DXF": the core writes a temporary file, the platform dialog saves its bytes.
  /// Null if the user cancelled the dialog.
  /// [drawing]: this instead of the session's document, called [title].
  Future<DxfReport?> exportDxf(
    DocumentSession s,
    String version,
    String savingLabel, {
    AiocadDocument? drawing,
    String? title,
  }) async {
    final dir = await Directory.systemTemp.createTemp('aiocad_dxf');
    try {
      final tmp = p.join(dir.path, 'export.dxf');
      final report = await presentJob(
        (drawing ?? s.document).exportDxf(tmp, version: version, title: title ?? s.title, pictures: services.dialogs.exportsBeside),
        savingLabel,
      );
      final saved = await services.dialogs.exportFile(
        withExtension(title ?? s.title, dxfExtension),
        await File(tmp).readAsBytes(),
        beside: {
          await for (final f in dir.list())
            if (f is File && f.path != tmp) p.basename(f.path): await f.readAsBytes(),
        },
      );
      return saved ? report : null;
    } finally {
      await dir.delete(recursive: true);
    }
  }

  Future<DocumentSession> recover(RecoveryEntry e, String loadingLabel) async {
    final doc = await presentJob(AiocadDocument.load(core, e.file.path), loadingLabel);
    doc.isDirty = true; // the recovered changes are not in the document's own file yet
    final s = DocumentSession(document: doc, title: e.title, path: e.originalPath, recoveryKey: e.key);
    recoveries = recoveries.where((r) => r.key != e.key).toList();
    return _add(s, unfinished: e.unfinished);
  }

  Future<void> discardRecovery(RecoveryEntry e) async {
    await services.recovery.forget(e.key);
    recoveries = recoveries.where((r) => r.key != e.key).toList();
    _notify();
  }

  Future<void> forgetRecent(String path) async {
    await services.recent.remove(path);
    recent = services.recent.load();
    _notify();
  }

  bool isOpen(String path) => sessions.any((s) => s.path == path);

  /// Phones, tablets: gives a document on the device, which isn't open, another name. False if there is one
  /// with that name.
  Future<bool> renameOnDevice(String path, String name) async {
    final to = appStoragePath(name);
    if (to == path) return true;
    if (File(to).existsSync()) return false;
    await File(path).rename(to);
    if (recent.any((f) => f.path == path)) {
      await services.recent.remove(path);
      await services.recent.add(to);
    }
    await refreshLists();
    return true;
  }

  /// Phones, tablets: deletes a document that isn't open from the device.
  Future<void> deleteFromDevice(String path) async {
    await File(path).delete();
    await services.recent.remove(path);
    await refreshLists();
  }

  /// The path a phone or tablet saves [name] to.
  String appStoragePath(String name) {
    // No folders, and nothing that file systems refuse or hide.
    final plain = name.replaceAll(RegExp(r'[/\\:*?"<>|\x00-\x1f]'), '_').trim().replaceFirst(RegExp(r'^\.+'), '');
    return p.join(services.documentsDir.path, withAiocadExtension(plain.isEmpty ? '_' : plain));
  }

  /// Crash-safe save to [path] (the session's own path if omitted).
  Future<void> save(DocumentSession s, String savingLabel, {String? path}) async {
    final target = p.absolute(path ?? s.path!);
    await Directory(p.dirname(target)).create(recursive: true);
    await presentJob(s.document.save(target), savingLabel);
    await _saved(s, target);
  }

  /// Desktop "Save as": the platform dialog writes the bytes.
  Future<bool> saveAs(DocumentSession s, String savingLabel) async {
    final data = await presentJob(s.document.serialize(), savingLabel);
    final target = await services.dialogs.saveAs(s.title, data.bytes);
    if (target == null) return false;
    s.document.markSaved(data.saveToken);
    await _saved(s, p.absolute(target));
    return true;
  }

  /// Mobile "Export a copy". Doesn't change the document's own file or dirty state.
  Future<bool> exportCopy(DocumentSession s, String savingLabel) async {
    final data = await presentJob(s.document.serialize(), savingLabel);
    return services.dialogs.exportCopy(s.title, data.bytes);
  }

  Future<void> _saved(DocumentSession s, String path) async {
    s.path = path;
    s.title = p.basenameWithoutExtension(path);
    s.touch();
    await services.recovery.remove(s.recoveryKey);
    _guard(s);
    s.autosavedRevision = -1;
    await services.recent.add(path);
    recent = services.recent.load();
    _notify();
  }

  /// Closes without asking; the UI asks about unsaved changes first.
  Future<void> close(DocumentSession s) async {
    await _autosaving; // so it can't write this session's recovery file after it is removed
    final i = sessions.indexOf(s);
    if (i < 0) return;
    sessions.removeAt(i);
    s.removeListener(_notify);
    if (_active == s) {
      _active = sessions.isEmpty ? null : sessions[i.clamp(0, sessions.length - 1)];
    }
    await services.recovery.forget(s.recoveryKey);
    // Nothing may be drawn between these two: it would be drawn from a document that is gone. (If
    // solids are being built, disposing waits for that to end, and the engine removes its file.)
    s.dispose();
    _notify();
  }

  /// Writes a recovery copy of every document changed since its last autosave. Runs from the
  /// timer and when the app goes to the background; never overlaps itself.
  Future<void> autosaveAll() => _autosaving ??= _autosaveOnce().whenComplete(() => _autosaving = null);

  Future<void> _autosaveOnce() async {
    for (final s in List.of(sessions)) {
      if (!sessions.contains(s) || !s.isDirty) continue;
      final revision = s.document.revision;
      if (revision == s.autosavedRevision) continue;
      try {
        final data = await s.document.serialize().result;
        if (!sessions.contains(s)) continue; // closed meanwhile: its recovery file is gone
        await services.recovery.write(s.recoveryKey, data.bytes, title: s.title, originalPath: s.path);
        s.autosavedRevision = revision;
      } on Object catch (e) {
        debugPrint('AIO-CAD autosave of "${s.title}" failed: $e');
      }
    }
  }

  @override
  void dispose() {
    _disposed = true;
    _autosaveTimer?.cancel();
    for (final s in sessions) {
      s.removeListener(_notify);
      s.dispose();
    }
    sessions.clear();
    super.dispose();
  }
}
