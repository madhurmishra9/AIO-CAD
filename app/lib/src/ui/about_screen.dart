// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/workspace.dart';
import 'speed_screen.dart';

const appVersion = '0.0.1';
const sourceUrl = 'https://github.com/madhurmishra9/aio-cad';

/// Versions, the licence (GPL-3.0-or-later, ADR-004), open-source licences, and diagnostics.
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
          Text(l.appTitle, style: theme.textTheme.headlineSmall),
          Text(l.versionLine(appVersion)),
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
            children: [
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
          if (core != null)
            Align(
              alignment: Alignment.centerLeft,
              child: OutlinedButton(
                key: const Key('measureSpeed'),
                onPressed: () => Navigator.of(
                  context,
                ).push(MaterialPageRoute<void>(builder: (_) => SpeedScreen(core: core))),
                child: Text(l.measureSpeed),
              ),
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
