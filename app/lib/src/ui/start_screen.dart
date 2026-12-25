// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import '../../l10n/app_localizations.dart';
import '../model/workspace.dart';
import '../services/app_log.dart';
import '../services/file_dialogs.dart';
import '../services/recovery_store.dart';
import '../services/updates.dart';
import '../version.dart';
import 'about_screen.dart';
import 'dialogs.dart';
import 'file_thumbnail.dart';
import 'gestures.dart';
import 'guide_ui.dart';
import 'report_screen.dart';

/// New / Open, crash recovery, recent files, and (phones, tablets) the documents on the device.
class StartScreen extends StatefulWidget {
  const StartScreen({super.key, required this.workspace});

  final Workspace workspace;

  @override
  State<StartScreen> createState() => _StartScreenState();
}

class _StartScreenState extends State<StartScreen> {
  AppLog get _log => widget.workspace.services.log;
  UpdateChecker get _updates => widget.workspace.services.updates;

  void _changed() => setState(() {});

  @override
  void initState() {
    super.initState();
    _updates.addListener(_changed);
    unawaited(_updates.checkDaily());
  }

  @override
  void dispose() {
    _updates.removeListener(_changed);
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final ws = widget.workspace;
    final theme = Theme.of(context);
    final engineMissing = ws.services.core == null;
    return Scaffold(
      appBar: AppBar(
        title: Text(l.appTitle),
        leading: ws.active == null
            ? null
            : IconButton(
                tooltip: l.backToDocument,
                icon: const Icon(Icons.arrow_back),
                onPressed: () => ws.activate(ws.active!),
              ),
        actions: [
          IconButton(
            key: const Key('startGuide'),
            tooltip: l.guide,
            icon: const Icon(Icons.help_outline),
            onPressed: () => Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => const GuideScreen())),
          ),
          IconButton(
            tooltip: l.about,
            icon: const Icon(Icons.info_outline),
            onPressed: () =>
                Navigator.of(context).push(MaterialPageRoute<void>(builder: (_) => AboutScreen(workspace: ws))),
          ),
        ],
      ),
      body: Center(
        child: ConstrainedBox(
          constraints: const BoxConstraints(maxWidth: 720),
          child: ListView(
            padding: const EdgeInsets.all(16),
            children: [
              if (engineMissing)
                Card(
                  color: theme.colorScheme.errorContainer,
                  child: ListTile(
                    leading: const Icon(Icons.error_outline),
                    title: Text(l.engineMissing),
                    subtitle: Text('${AiocadCore.loadError}'),
                  ),
                ),
              if (_log.report != null)
                _Notice(
                  key: const Key('crashNotice'),
                  icon: Icons.report_outlined,
                  title: l.crashTitle,
                  text: l.crashMessage,
                  action: l.crashShow,
                  onAction: () => Navigator.of(context).push(
                    MaterialPageRoute<void>(builder: (_) => ReportScreen(services: ws.services, crash: true)),
                  ),
                  onDismiss: () => setState(_log.dismissReport),
                ),
              if (_updates.available case final v?)
                _Notice(
                  key: const Key('updateNotice'),
                  icon: Icons.new_releases_outlined,
                  title: l.updateAvailable(v),
                  action: l.updateGet(v),
                  onAction: () => unawaited(openLink(context, releasesUrl)),
                  onDismiss: () => unawaited(_updates.dismiss()),
                ),
              Wrap(
                spacing: 12,
                runSpacing: 12,
                children: [
                  FilledButton.icon(
                    key: const Key('newDocument'),
                    onPressed: engineMissing ? null : () => ws.newDocument(l.untitled),
                    icon: const Icon(Icons.add),
                    label: Text(l.newDocument),
                  ),
                  OutlinedButton.icon(
                    key: const Key('openDocument'),
                    onPressed: engineMissing ? null : () => openDocument(context, ws),
                    icon: const Icon(Icons.folder_open),
                    label: Text(ws.services.dialogs.savesInAppStorage ? l.importDocument : l.openDocument),
                  ),
                ],
              ),
              if (ws.recoveries.isNotEmpty) ...[
                const SizedBox(height: 24),
                Text(l.recoverTitle, style: theme.textTheme.titleMedium),
                Text(l.recoverMessage, style: theme.textTheme.bodySmall),
                for (final r in ws.recoveries)
                  Card(
                    child: ListTile(
                      key: Key('recovery-${r.key}'),
                      leading: const Icon(Icons.restore),
                      title: Text(r.title),
                      subtitle: Text(r.unfinished ? l.unfinishedAt(r.savedAt) : l.autosavedAt(r.savedAt)),
                      trailing: Wrap(
                        spacing: 4,
                        children: [
                          TextButton(onPressed: () => ws.discardRecovery(r), child: Text(l.discard)),
                          FilledButton(
                            key: Key('recover-${r.key}'),
                            onPressed: engineMissing ? null : () => _recover(context, r),
                            child: Text(l.recover),
                          ),
                        ],
                      ),
                    ),
                  ),
              ],
              if (ws.sessions.isNotEmpty) ...[
                const SizedBox(height: 24),
                Text(l.openDocuments, style: theme.textTheme.titleMedium),
                for (final s in ws.sessions)
                  ListTile(
                    leading: const Icon(Icons.description_outlined),
                    title: Text(s.isDirty ? '${s.title} •' : s.title),
                    onTap: () => ws.activate(s),
                  ),
              ],
              if (ws.recent.isNotEmpty) ...[
                const SizedBox(height: 24),
                Text(l.recentFiles, style: theme.textTheme.titleMedium),
                for (final f in ws.recent)
                  RowMenu(
                    child: ListTile(
                      leading: FileThumbnail(core: ws.services.core, path: f.path, icon: Icons.history),
                      title: Text(f.name),
                      subtitle: Text('${f.path}\n${l.openedAt(f.openedAt)}'),
                      isThreeLine: true,
                      onTap: engineMissing ? null : () => _open(context, f.path),
                      trailing: PopupMenuButton<void>(
                        key: Key('recent-menu-${f.name}'),
                        tooltip: l.stepMenu(f.name),
                        itemBuilder: (_) => [
                          PopupMenuItem(
                            key: const Key('recent-forget'),
                            onTap: () => ws.forgetRecent(f.path),
                            child: Text(l.forgetRecent),
                          ),
                        ],
                      ),
                    ),
                  ),
              ],
              if (ws.services.dialogs.savesInAppStorage && ws.deviceDocuments.isNotEmpty) ...[
                const SizedBox(height: 24),
                Text(l.onThisDevice, style: theme.textTheme.titleMedium),
                for (final f in ws.deviceDocuments)
                  RowMenu(
                    key: Key('document-${p.basenameWithoutExtension(f.path)}'),
                    child: ListTile(
                      leading: FileThumbnail(core: ws.services.core, path: f.path, icon: Icons.description_outlined),
                      title: Text(p.basenameWithoutExtension(f.path)),
                      onTap: engineMissing ? null : () => _open(context, f.path),
                      trailing: _DeviceDocumentMenu(workspace: ws, path: f.path),
                    ),
                  ),
              ],
            ],
          ),
        ),
      ),
    );
  }

  Future<void> _recover(BuildContext context, RecoveryEntry entry) async {
    final l = AppLocalizations.of(context);
    try {
      await widget.workspace.recover(entry, l.opening);
    } on Object catch (e) {
      if (context.mounted) showError(context, e);
    }
  }

  Future<void> _open(BuildContext context, String path) async {
    final l = AppLocalizations.of(context);
    try {
      await widget.workspace.openPath(path, l);
    } on Object catch (e) {
      if (context.mounted) showError(context, e);
    }
  }
}

/// Something to know at the start, with one thing to do about it.
class _Notice extends StatelessWidget {
  const _Notice({
    super.key,
    required this.icon,
    required this.title,
    this.text,
    required this.action,
    required this.onAction,
    required this.onDismiss,
  });

  final IconData icon;
  final String title, action;
  final String? text;
  final VoidCallback onAction, onDismiss;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return Padding(
      padding: const EdgeInsets.only(bottom: 16),
      child: Card(
        margin: EdgeInsets.zero,
        child: Padding(
          padding: const EdgeInsets.fromLTRB(16, 16, 16, 8),
          child: Column(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Row(
                children: [
                  Icon(icon),
                  const SizedBox(width: 12),
                  Expanded(child: Text(title, style: Theme.of(context).textTheme.titleMedium)),
                ],
              ),
              if (text case final t?) Padding(padding: const EdgeInsets.only(top: 8), child: Text(t)),
              const SizedBox(height: 8),
              Wrap(
                spacing: 8,
                children: [
                  FilledButton.tonal(onPressed: onAction, child: Text(action)),
                  TextButton(onPressed: onDismiss, child: Text(l.dismiss)),
                ],
              ),
            ],
          ),
        ),
      ),
    );
  }
}

/// Export a copy of, rename or delete a document in the app's own storage.
class _DeviceDocumentMenu extends StatelessWidget {
  const _DeviceDocumentMenu({required this.workspace, required this.path});

  final Workspace workspace;
  final String path;

  Future<void> _run(BuildContext context, String what) async {
    final l = AppLocalizations.of(context);
    final name = p.basenameWithoutExtension(path);
    try {
      switch (what) {
        case 'export':
          await workspace.services.dialogs.exportCopy(name, await File(path).readAsBytes());
        case 'rename':
          final to = await askText(context, title: l.rename, initial: name, action: l.rename);
          if (to == null || !context.mounted) return;
          if (!await workspace.renameOnDevice(path, to) && context.mounted) showError(context, l.nameTaken(to));
        case 'delete':
          final sure = await confirm(context, title: l.deleteWhat(name), message: l.deleteDocumentMessage, action: l.delete);
          if (sure) await workspace.deleteFromDevice(path);
      }
    } on Object catch (e) {
      if (context.mounted) showError(context, e is FileSystemException ? e.message : e);
    }
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final name = p.basenameWithoutExtension(path), open = workspace.isOpen(path);
    return PopupMenuButton<String>(
      key: Key('document-menu-$name'),
      tooltip: l.stepMenu(name),
      onSelected: (v) => unawaited(_run(context, v)),
      itemBuilder: (_) => [
        PopupMenuItem(key: const Key('document-export'), value: 'export', child: Text(l.exportCopy)),
        PopupMenuItem(key: const Key('document-rename'), value: 'rename', enabled: !open, child: Text(l.rename)),
        PopupMenuItem(key: const Key('document-delete'), value: 'delete', enabled: !open, child: Text(l.delete)),
      ],
    );
  }
}

/// Open (desktop) or import (phones, tablets) through the platform's file dialog.
Future<void> openDocument(BuildContext context, Workspace ws) async {
  final l = AppLocalizations.of(context);
  try {
    final picked = await ws.services.dialogs.pickDocument();
    if (picked == null) return;
    if (isDrawingName(picked.name)) {
      await ws.importDrawing(
        picked.name,
        l.opening,
        path: picked.path,
        bytes: picked.path == null ? picked.bytes : null,
      );
    } else if (ModelFile.formatOf(picked.name) != null) {
      await ws.openModel(picked.name, l, path: picked.path, bytes: picked.path == null ? picked.bytes : null);
    } else if (picked.path != null) {
      await ws.openPath(picked.path!, l);
    } else if (picked.bytes != null) {
      await ws.openBytes(picked.name, picked.bytes!, l.opening);
    }
  } on Object catch (e) {
    if (context.mounted) showError(context, e is FileSystemException ? e.message : e);
  }
}
