// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:convert';

import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';
import 'package:url_launcher/url_launcher.dart';

import '../../l10n/app_localizations.dart';
import '../services/app_services.dart';
import '../version.dart';
import 'dialogs.dart';

/// Opens a page in the browser, or copies its address where that isn't possible.
Future<void> openLink(BuildContext context, String url) async {
  final l = AppLocalizations.of(context);
  try {
    if (await launchUrl(Uri.parse(url), mode: LaunchMode.externalApplication)) return;
  } on PlatformException {
    // no browser
  } on MissingPluginException {
    // a test
  }
  await Clipboard.setData(ClipboardData(text: url));
  if (context.mounted) showError(context, l.linkCopied(url));
}

/// The log of this session, or what the last one left when it crashed: to read, and to pass on if the user
/// wants to.
class ReportScreen extends StatelessWidget {
  const ReportScreen({super.key, required this.services, required this.crash});

  final AppServices services;
  final bool crash;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final text = (crash ? services.log.report : services.log.session) ?? '';
    return Scaffold(
      appBar: AppBar(title: Text(crash ? l.crashTitle : l.logTitle)),
      body: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Flexible(
            child: SingleChildScrollView(
              padding: const EdgeInsets.fromLTRB(16, 0, 16, 8),
              child: Column(
                crossAxisAlignment: CrossAxisAlignment.start,
                children: [
                  Text(l.logStays),
                  const SizedBox(height: 8),
                  Wrap(
                    spacing: 8,
                    runSpacing: 4,
                    children: [
                      FilledButton.icon(
                        key: const Key('logCopy'),
                        icon: const Icon(Icons.copy),
                        label: Text(l.copy),
                        onPressed: () async {
                          await Clipboard.setData(ClipboardData(text: text));
                          if (context.mounted) showError(context, l.copied);
                        },
                      ),
                      OutlinedButton.icon(
                        key: const Key('logSave'),
                        icon: const Icon(Icons.save_alt),
                        label: Text(l.logSave),
                        onPressed: () async {
                          try {
                            await services.dialogs.exportFile('aio-cad-log.txt', utf8.encode(text));
                          } on Object catch (e) {
                            if (context.mounted) showError(context, e);
                          }
                        },
                      ),
                      OutlinedButton.icon(
                        key: const Key('logIssues'),
                        icon: const Icon(Icons.open_in_new),
                        label: Text(l.logIssues),
                        onPressed: () => unawaited(openLink(context, issuesUrl)),
                      ),
                    ],
                  ),
                  const SizedBox(height: 16),
                  SelectableText(
                    text,
                    key: const Key('logText'),
                    style: Theme.of(context).textTheme.bodySmall?.copyWith(fontFamily: 'monospace'),
                  ),
                ],
              ),
            ),
          ),
        ],
      ),
    );
  }
}
