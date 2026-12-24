// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:async';
import 'dart:io' show FileSystemException;
import 'dart:ui' show AppExitResponse;

import 'package:aiocad_viewport/aiocad_viewport.dart' show OpenedFiles;
import 'package:material_ui/material_ui.dart';

import '../l10n/app_localizations.dart';
import 'model/workspace.dart';
import 'part/import_ui.dart';
import 'services/app_services.dart';
import 'ui/dialogs.dart';
import 'ui/document_screen.dart';
import 'ui/job_dialog.dart';
import 'ui/start_screen.dart';

const _seed = Color(0xFF2F6FB0);

ThemeData _theme(Brightness b) => ThemeData(
  colorScheme: ColorScheme.fromSeed(seedColor: _seed, brightness: b),
  visualDensity: VisualDensity.adaptivePlatformDensity,
);

/// The app: start screen, open documents, autosave and recovery.
class AiocadApp extends StatefulWidget {
  const AiocadApp({super.key, required this.services, this.initialPaths = const []});

  final AppServices services;

  /// Documents to open at start (desktop command line).
  final List<String> initialPaths;

  @override
  State<AiocadApp> createState() => AiocadAppState();
}

class AiocadAppState extends State<AiocadApp> {
  final _navigator = GlobalKey<NavigatorState>();
  final _messenger = GlobalKey<ScaffoldMessengerState>();
  late final Workspace workspace = Workspace(widget.services);
  late final AppLifecycleListener _lifecycle;

  @override
  void initState() {
    super.initState();
    workspace.presentJob = <T>(job, label) => presentJob(_navigator, job, label);
    workspace.chooseModel = (file, name, units) => chooseModel(_navigator, file, name, units);
    _lifecycle = AppLifecycleListener(
      onStateChange: (state) {
        // The OS may kill a backgrounded app without warning: save recovery copies now.
        if (state == AppLifecycleState.paused || state == AppLifecycleState.hidden) {
          unawaited(workspace.autosaveAll());
        }
      },
      onExitRequested: _onExitRequested,
    );
    unawaited(_start());
  }

  Future<void> _start() async {
    await workspace.init();
    final ctx = _navigator.currentContext;
    final l = ctx != null && ctx.mounted ? AppLocalizations.of(ctx) : lookupAppLocalizations(const Locale('en'));
    workspace.rollbackLabel = l.opRollback;
    for (final path in widget.initialPaths) {
      try {
        await workspace.openPath(path, l);
      } on Object catch (e) {
        _messenger.currentState?.showSnackBar(SnackBar(content: Text('$path: $e')));
      }
    }
    // "Open with" on Android, document types on iOS and macOS.
    await OpenedFiles.listen((f) async {
      try {
        await workspace.openFromOs(f, l);
      } on Object catch (e) {
        final reason = e is FileSystemException ? e.message : '$e';
        _messenger.currentState?.showSnackBar(SnackBar(content: Text('${f.name}: $reason')));
      }
    });
  }

  /// Desktop window close / app quit with unsaved changes.
  Future<AppExitResponse> _onExitRequested() async {
    final ctx = _navigator.currentContext;
    for (final s in List.of(workspace.sessions)) {
      if (!s.isDirty) {
        await workspace.close(s);
        continue;
      }
      if (ctx == null || !ctx.mounted) return AppExitResponse.cancel;
      workspace.activate(s);
      if (!await closeSession(ctx, workspace, s)) return AppExitResponse.cancel;
    }
    return AppExitResponse.exit;
  }

  @override
  void dispose() {
    _lifecycle.dispose();
    workspace.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    return MaterialApp(
      navigatorKey: _navigator,
      scaffoldMessengerKey: _messenger,
      onGenerateTitle: (context) => AppLocalizations.of(context).appTitle,
      debugShowCheckedModeBanner: false,
      theme: _theme(Brightness.light),
      darkTheme: _theme(Brightness.dark),
      localizationsDelegates: AppLocalizations.localizationsDelegates,
      supportedLocales: AppLocalizations.supportedLocales,
      home: ListenableBuilder(
        listenable: workspace,
        builder: (context, _) {
          final active = workspace.active;
          if (workspace.showingHome || active == null) return StartScreen(workspace: workspace);
          return DocumentScreen(workspace: workspace, session: active);
        },
      ),
    );
  }
}
