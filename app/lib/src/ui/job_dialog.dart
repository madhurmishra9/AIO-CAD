// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';

/// How long a job may run before the progress dialog appears (ADR-009).
const jobDialogDelay = Duration(milliseconds: 300);

/// Waits for [job]; if it is still running after [jobDialogDelay], shows a modal dialog with
/// its progress and a Cancel button until it finishes.
Future<T> presentJob<T>(GlobalKey<NavigatorState> navigator, AiocadJob<T> job, String label) async {
  final done = job.result.then((_) {}, onError: (_) {});
  final finishedQuickly = await Future.any([done.then((_) => true), Future.delayed(jobDialogDelay, () => false)]);
  final context = navigator.currentContext;
  if (!finishedQuickly && context != null && context.mounted) {
    final dialog = showDialog<void>(
      context: context,
      barrierDismissible: false,
      builder: (context) => _JobDialog(job: job, label: label),
    );
    await done;
    if (navigator.currentState?.mounted ?? false) navigator.currentState!.pop();
    await dialog;
  }
  return job.result;
}

class _JobDialog extends StatefulWidget {
  const _JobDialog({required this.job, required this.label});

  final AiocadJob<Object?> job;
  final String label;

  @override
  State<_JobDialog> createState() => _JobDialogState();
}

class _JobDialogState extends State<_JobDialog> {
  late final Timer _poll;

  @override
  void initState() {
    super.initState();
    _poll = Timer.periodic(const Duration(milliseconds: 100), (_) => setState(() {}));
  }

  @override
  void dispose() {
    _poll.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final job = widget.job;
    return PopScope(
      canPop: false,
      child: AlertDialog(
        title: Text(widget.label),
        content: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            LinearProgressIndicator(value: job.progress > 0 ? job.progress : null),
            const SizedBox(height: 12),
            Text(job.cancelRequested ? l.jobCancelling : l.jobPercent((job.progress * 100).round())),
          ],
        ),
        actions: [
          TextButton(
            onPressed: job.cancelRequested ? null : () => setState(job.cancel),
            child: Text(l.cancel),
          ),
        ],
      ),
    );
  }
}
