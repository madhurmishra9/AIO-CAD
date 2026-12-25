// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/workspace.dart';
import '../services/updates.dart';
import '../version.dart';
import 'dialogs.dart';
import 'report_screen.dart';
import 'speed_screen.dart';

/// Versions, the update check, the licence (GPL-3.0-or-later, ADR-004), open-source licences, and diagnostics.
class AboutScreen extends StatelessWidget {
  const AboutScreen({super.key, required this.workspace, this.viewport});

  final Workspace workspace;

  /// The open document's viewport, for the backend in Diagnostics.
  final AiocadViewportController? viewport;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final core = workspace.services.core;
    return Scaffold(
      appBar: AppBar(title: Text(l.about)),
      body: ListView(
        padding: const EdgeInsets.all(16),
        children: [
          Row(
            children: [
              const ExcludeSemantics(child: Image(image: AssetImage('assets/icon.png'), width: 64, height: 64)),
              const SizedBox(width: 16),
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(l.appTitle, style: theme.textTheme.headlineSmall),
                    Text(l.versionLine(appVersion)),
                  ],
                ),
              ),
            ],
          ),
          if (offersUpdateCheck) _Updates(updates: workspace.services.updates),
          const SizedBox(height: 16),
          Text(l.licenceNotice),
          const SizedBox(height: 8),
          SelectableText(
            sourceUrl,
            key: const Key('sourceUrl'),
            style: TextStyle(color: theme.colorScheme.primary),
          ),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            runSpacing: 4,
            children: [
              OutlinedButton(
                key: const Key('openSource'),
                onPressed: () => openLink(context, sourceUrl),
                child: Text(l.openSource),
              ),
              OutlinedButton(
                onPressed: () => Clipboard.setData(const ClipboardData(text: sourceUrl)),
                child: Text(l.copySourceLink),
              ),
              FilledButton(
                key: const Key('licences'),
                onPressed: () =>
                    showLicensePage(context: context, applicationName: l.appTitle, applicationVersion: appVersion),
                child: Text(l.openSourceLicences),
              ),
            ],
          ),
          const SizedBox(height: 24),
          Text(l.diagnostics, style: theme.textTheme.titleMedium),
          const SizedBox(height: 8),
          SelectableText(_diagnostics(l, core), key: const Key('diagnostics'), style: theme.textTheme.bodySmall),
          const SizedBox(height: 8),
          Wrap(
            spacing: 8,
            runSpacing: 4,
            children: [
              if (core != null)
                OutlinedButton(
                  key: const Key('measureSpeed'),
                  onPressed: () => Navigator.of(
                    context,
                  ).push(MaterialPageRoute<void>(builder: (_) => SpeedScreen(core: core))),
                  child: Text(l.measureSpeed),
                ),
              OutlinedButton(
                key: const Key('showLog'),
                onPressed: () => Navigator.of(context).push(
                  MaterialPageRoute<void>(builder: (_) => ReportScreen(services: workspace.services, crash: false)),
                ),
                child: Text(l.logTitle),
              ),
            ],
          ),
        ],
      ),
    );
  }

  String _diagnostics(AppLocalizations l, AiocadCore? core) {
    final lines = <String>['${Platform.operatingSystem} ${Platform.operatingSystemVersion}'];
    if (core == null) {
      lines.add(l.engineMissing);
      lines.add('${AiocadCore.loadError}');
      return lines.join('\n');
    }
    lines.add('Engine ${core.version} · OCCT ${core.occtVersion} · Filament ${core.rendererVersion}');
    lines.add('File format: .aiocad schema ${core.fileSchemaVersion}');
    try {
      final v = core.boxVolume(120, 80, 40);
      final (tris, segs) = core.boxMeshStats(40, 30, 20);
      lines.add(l.kernelCheck(v.toStringAsFixed(0), tris, segs));
    } on AiocadCoreException catch (e) {
      lines.add('Kernel check failed: ${e.message}');
    }
    final vp = viewport;
    if (vp != null) {
      lines.add(vp.isReady ? l.viewportBackend(vp.backendName) : (vp.error ?? l.viewportStarting));
    }
    return lines.join('\n');
  }
}

/// The switch for the update check, and a check at once.
class _Updates extends StatefulWidget {
  const _Updates({required this.updates});

  final UpdateChecker updates;

  @override
  State<_Updates> createState() => _UpdatesState();
}

class _UpdatesState extends State<_Updates> {
  bool _busy = false;

  Future<void> _check() async {
    final l = AppLocalizations.of(context);
    setState(() => _busy = true);
    String said;
    try {
      final v = await widget.updates.check();
      said = v == null ? l.updateNone : l.updateAvailable(v);
    } on Object {
      said = l.updateFailed;
    }
    if (!mounted) return;
    setState(() => _busy = false);
    showError(context, said);
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final u = widget.updates;
    return ListenableBuilder(
      listenable: u,
      builder: (context, _) => Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          SwitchListTile(
            key: const Key('updateCheck'),
            contentPadding: EdgeInsets.zero,
            title: Text(l.updateSwitch),
            subtitle: Text(l.updateExplained),
            value: u.on,
            onChanged: (v) async {
              await u.setOn(v);
              if (v) await u.checkDaily();
            },
          ),
          Wrap(
            spacing: 8,
            runSpacing: 4,
            children: [
              OutlinedButton(key: const Key('updateNow'), onPressed: _busy ? null : _check, child: Text(l.updateNow)),
              if (u.available case final v?)
                FilledButton(onPressed: () => openLink(context, releasesUrl), child: Text(l.updateGet(v))),
            ],
          ),
        ],
      ),
    );
  }
}
