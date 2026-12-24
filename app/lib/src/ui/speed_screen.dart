// SPDX-License-Identifier: GPL-3.0-or-later
// About → Diagnostics → Measure 3D performance: the budgets of the brief, on the device in hand
// (KNOWN_GAPS G12).
import 'dart:async';
import 'dart:io';
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import 'about_screen.dart' show appVersion;
import 'dialogs.dart';

enum _Stage { idle, building, preparing, turning, done }

class SpeedScreen extends StatefulWidget {
  const SpeedScreen({super.key, required this.core, this.turnFor = const Duration(seconds: 10)});

  final AiocadCore core;
  final Duration turnFor;

  @override
  State<SpeedScreen> createState() => _SpeedScreenState();
}

class _SpeedScreenState extends State<SpeedScreen> with SingleTickerProviderStateMixin {
  final _viewport = AiocadViewportController();
  late final Ticker _ticker = createTicker(_tick);
  AiocadJob<Object?>? _job;
  AiocadDocument? _part;
  Timer? _poll;
  _Stage _stage = _Stage.idle;
  PartSpeed? _speed;
  int _triangles = 0;

  // While it turns: how often the screen and the engine had a new picture.
  int _ticks = 0, _shown = 0, _lastFrame = 0;
  Duration _since = Duration.zero, _worst = Duration.zero, _took = Duration.zero;

  /// The results in words, one per line; null before there are any.
  String? _results(AppLocalizations l) {
    final s = _speed;
    if (s == null) return null;
    final seconds = _took.inMicroseconds / 1e6;
    return [
      '${l.appTitle} $appVersion · ${Platform.operatingSystem} ${Platform.operatingSystemVersion}',
      if (_turned case final size?) l.speedView(_viewport.backendName, size.width.round(), size.height.round()),
      l.speedRebuild(s.features, s.build.round()),
      l.speedChange(s.change.round()),
      if (seconds > 0) ...[
        l.speedFrames(_triangles, (_shown / seconds).round(), (_ticks / seconds).round()),
        l.speedWorst((_worst.inMicroseconds / 1000).round()),
      ] else
        ?_viewport.error,
    ].join('\n');
  }

  /// The picture's size in pixels while it turned.
  Size? _turned;

  Future<void> _start() async {
    _viewport.document = null;
    _part?.dispose();
    setState(() {
      _part = null;
      _speed = null;
      _took = Duration.zero;
      _turned = null;
      _stage = _Stage.building;
    });
    final job = AiocadDocument.measureSpeed(widget.core);
    _job = job;
    try {
      final r = await job.result;
      if (!mounted) {
        r.document.dispose();
        return;
      }
      _part = r.document;
      _viewport.document = r.document;
      setState(() {
        _speed = r.speed;
        _stage = _viewport.error == null ? _Stage.preparing : _Stage.done;
      });
      if (_stage == _Stage.preparing) _waitForPart();
    } on Object catch (e) {
      if (!mounted) return;
      setState(() => _stage = _Stage.idle);
      showError(context, e);
    } finally {
      _job = null;
    }
  }

  /// Until the solid is built and has been shown for a moment.
  void _waitForPart() {
    var calm = 0;
    _poll = Timer.periodic(const Duration(milliseconds: 100), (t) {
      final part = _part;
      if (part == null || _viewport.error != null) {
        t.cancel();
        setState(() => _stage = _Stage.done);
        return;
      }
      calm = part.partBusy || part.partState.bodies.isEmpty || _viewport.frameCount == 0 ? 0 : calm + 1;
      if (calm < 10) return;
      t.cancel();
      _triangles = part.partState.triangles;
      _ticks = _shown = 0;
      _since = _worst = Duration.zero;
      _lastFrame = _viewport.frameCount;
      _turned = _viewport.frameSize;
      setState(() => _stage = _Stage.turning);
      _ticker.start();
    });
  }

  void _tick(Duration at) {
    final frame = _viewport.frameCount;
    if (_ticks > 0 && frame != _lastFrame) {
      ++_shown;
      final wait = at - _since;
      if (wait > _worst) _worst = wait;
      _since = at;
    }
    _lastFrame = frame;
    if (at >= widget.turnFor) {
      _ticker.stop();
      setState(() {
        _took = at;
        _stage = _Stage.done;
      });
      return;
    }
    ++_ticks;
    _viewport.orbitBy(Offset(3, math.sin(at.inMilliseconds / 1000)));
  }

  @override
  void dispose() {
    _job?.cancel();
    _poll?.cancel();
    _ticker.dispose();
    _viewport.document = null;
    _viewport.dispose();
    _part?.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final text = _stage == _Stage.done ? _results(l) : null;
    final running = _stage != _Stage.idle && _stage != _Stage.done;
    return Scaffold(
      appBar: AppBar(title: Text(l.measureSpeed)),
      body: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Expanded(child: AiocadViewport(controller: _viewport)),
          SafeArea(
            top: false,
            child: ConstrainedBox(
              constraints: BoxConstraints(maxHeight: MediaQuery.sizeOf(context).height / 2),
              child: SingleChildScrollView(
                padding: const EdgeInsets.all(16),
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    if (_stage == _Stage.idle) Text(l.speedIntro),
                    if (running) ...[
                      Text(switch (_stage) {
                        _Stage.building => l.speedBuilding,
                        _Stage.preparing => l.speedPreparing,
                        _ => l.speedTurning,
                      }),
                      const SizedBox(height: 12),
                      const LinearProgressIndicator(),
                    ],
                    if (text != null) SelectableText(text, key: const Key('speedResults')),
                    const SizedBox(height: 12),
                    Wrap(
                      spacing: 8,
                      children: [
                        FilledButton(
                          key: const Key('speedStart'),
                          onPressed: running ? null : () => unawaited(_start()),
                          child: Text(_stage == _Stage.done ? l.speedAgain : l.speedStart),
                        ),
                        if (text != null)
                          OutlinedButton(
                            onPressed: () => Clipboard.setData(ClipboardData(text: text)),
                            child: Text(l.copyResults),
                          ),
                      ],
                    ),
                  ],
                ),
              ),
            ),
          ),
        ],
      ),
    );
  }
}
