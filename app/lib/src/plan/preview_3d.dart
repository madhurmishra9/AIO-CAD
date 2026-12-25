// SPDX-License-Identifier: GPL-3.0-or-later
// Plan mode's 3D preview (M3 step 10): the plan in 3D beside the drawing (tablets, desktops) or
// in its place (phones). Orbit, or walk at eye height: a joystick to move and a drag to look on
// touch screens, WASD or the arrow keys and the mouse on desktops.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/scheduler.dart';
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';

class PlanPreview extends StatefulWidget {
  const PlanPreview({super.key, required this.session, this.onClose});

  final DocumentSession session;

  /// Phones: back to the drawing. Null where the preview sits beside it.
  final VoidCallback? onClose;

  @override
  State<PlanPreview> createState() => PlanPreviewState();
}

class PlanPreviewState extends State<PlanPreview> with SingleTickerProviderStateMixin {
  /// Walking speed (mm per second) at full stick or a held key, and the arrow keys' turn rate.
  static const speed = 1400.0, turnRate = 90.0;

  final viewport = AiocadViewportController();
  final _focus = FocusNode(debugLabel: 'preview');
  final _keys = <LogicalKeyboardKey>{};
  late final Ticker _ticker = createTicker(_tick);
  Duration _last = Duration.zero;
  Offset _stick = Offset.zero; // the joystick, within the unit circle (y down)

  bool get walking => viewport.walking;

  @override
  void initState() {
    super.initState();
    viewport.document = widget.session.document;
    _showFloor();
    widget.session.addListener(_showFloor);
    viewport.addListener(_changed);
  }

  @override
  void didUpdateWidget(PlanPreview oldWidget) {
    super.didUpdateWidget(oldWidget);
    if (oldWidget.session != widget.session) {
      oldWidget.session.removeListener(_showFloor);
      widget.session.addListener(_showFloor);
      viewport.setFloor(0, upTo: false);
      viewport.document = widget.session.document;
      _showFloor();
    }
  }

  void _showFloor() {
    viewport.setFloor(widget.session.floor, upTo: widget.session.upToFloor);
    viewport.planByLayer = widget.session.planByLayer;
  }

  void _toggleColours() {
    widget.session.planByLayer = !widget.session.planByLayer;
    _showFloor();
  }

  @override
  void dispose() {
    widget.session.removeListener(_showFloor);
    _ticker.dispose();
    viewport.removeListener(_changed);
    viewport.dispose();
    _focus.dispose();
    super.dispose();
  }

  void _changed() {
    if (mounted) setState(() {});
  }

  void setWalking(bool on) {
    if (on == walking) return;
    if (on) {
      viewport.beginWalk();
      if (!viewport.walking) return; // no viewport yet
      _last = Duration.zero;
      _ticker.start();
      _focus.requestFocus();
    } else {
      _ticker.stop();
      _keys.clear();
      _stick = Offset.zero;
      viewport.endWalk();
    }
  }

  /// One frame's movement from the held keys and the joystick, [dt] seconds long.
  void step(double dt) {
    bool held(List<LogicalKeyboardKey> ks) => ks.any(_keys.contains);
    double axis(List<LogicalKeyboardKey> plus, List<LogicalKeyboardKey> minus) =>
        (held(plus) ? 1.0 : 0.0) - (held(minus) ? 1.0 : 0.0);
    final forward =
        axis(
          [LogicalKeyboardKey.keyW, LogicalKeyboardKey.arrowUp],
          [LogicalKeyboardKey.keyS, LogicalKeyboardKey.arrowDown],
        ) -
        _stick.dy;
    final right = axis([LogicalKeyboardKey.keyD], [LogicalKeyboardKey.keyA]) + _stick.dx;
    final turn = axis(
      [LogicalKeyboardKey.arrowLeft, LogicalKeyboardKey.keyQ],
      [LogicalKeyboardKey.arrowRight, LogicalKeyboardKey.keyE],
    );
    if (forward == 0 && right == 0 && turn == 0) return;
    viewport.walk(forward * speed * dt, right * speed * dt, turn: turn * turnRate * dt);
  }

  void _tick(Duration elapsed) {
    final dt = ((elapsed - _last).inMicroseconds / 1e6).clamp(0.0, 0.1);
    _last = elapsed;
    step(dt);
  }

  KeyEventResult _onKey(FocusNode node, KeyEvent event) {
    if (!walking) return KeyEventResult.ignored;
    if (event is KeyDownEvent || event is KeyRepeatEvent) {
      _keys.add(event.logicalKey);
    } else if (event is KeyUpEvent) {
      _keys.remove(event.logicalKey);
    }
    final moves = {
      LogicalKeyboardKey.keyW,
      LogicalKeyboardKey.keyA,
      LogicalKeyboardKey.keyS,
      LogicalKeyboardKey.keyD,
      LogicalKeyboardKey.keyQ,
      LogicalKeyboardKey.keyE,
      LogicalKeyboardKey.arrowUp,
      LogicalKeyboardKey.arrowDown,
      LogicalKeyboardKey.arrowLeft,
      LogicalKeyboardKey.arrowRight,
    };
    if (event.logicalKey == LogicalKeyboardKey.escape && event is KeyDownEvent) {
      setWalking(false);
      return KeyEventResult.handled;
    }
    return moves.contains(event.logicalKey) ? KeyEventResult.handled : KeyEventResult.ignored;
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final scheme = Theme.of(context).colorScheme;
    return Focus(
      focusNode: _focus,
      onKeyEvent: _onKey,
      child: Stack(
        fit: StackFit.expand,
        children: [
          ClipRect(
            child: Listener(
              onPointerDown: (_) => _focus.requestFocus(),
              child: AiocadViewport(key: const Key('preview-viewport'), controller: viewport),
            ),
          ),
          Positioned(
            left: 12,
            top: 12,
            child: SegmentedButton<bool>(
              key: const Key('preview-mode'),
              showSelectedIcon: false,
              segments: [
                ButtonSegment(
                  value: false,
                  icon: const Icon(Icons.threed_rotation, key: Key('preview-orbit')),
                  label: Text(l.previewOrbit),
                  tooltip: l.previewOrbitTip,
                ),
                ButtonSegment(
                  value: true,
                  icon: const Icon(Icons.directions_walk, key: Key('preview-walk')),
                  label: Text(l.previewWalk),
                  tooltip: l.previewWalkTip,
                ),
              ],
              selected: {walking},
              onSelectionChanged: (v) => setWalking(v.first),
            ),
          ),
          Positioned(
            left: 12,
            top: 60,
            child: IconButton.filledTonal(
              key: const Key('preview-colours'),
              isSelected: viewport.planByLayer,
              tooltip: viewport.planByLayer ? l.previewByMaterial : l.previewByLayer,
              icon: const Icon(Icons.layers_outlined),
              selectedIcon: const Icon(Icons.layers),
              onPressed: _toggleColours,
            ),
          ),
          if (widget.onClose != null)
            Positioned(
              right: 8,
              top: 8,
              child: IconButton.filledTonal(
                key: const Key('preview-close'),
                tooltip: l.previewClose,
                icon: const Icon(Icons.close),
                onPressed: widget.onClose,
              ),
            ),
          if (walking) ...[
            Positioned(
              left: 24,
              bottom: 24,
              child: Joystick(key: const Key('walk-joystick'), onChanged: (v) => _stick = v),
            ),
            Positioned(
              right: 12,
              bottom: 12,
              child: IgnorePointer(
                child: DecoratedBox(
                  decoration: BoxDecoration(
                    color: scheme.surface.withValues(alpha: 0.85),
                    borderRadius: BorderRadius.circular(8),
                  ),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 10, vertical: 6),
                    child: Text(l.previewWalkHint, style: Theme.of(context).textTheme.bodySmall),
                  ),
                ),
              ),
            ),
          ] else
            Positioned(
              right: 12,
              bottom: 12,
              child: FloatingActionButton.small(
                key: const Key('preview-fit'),
                heroTag: null,
                tooltip: l.fitView,
                onPressed: viewport.fitAll,
                child: const Icon(Icons.fit_screen),
              ),
            ),
        ],
      ),
    );
  }
}

/// A thumb stick: drag the knob within the ring. Reports the knob's offset in the unit circle
/// (y down), and zero when released.
class Joystick extends StatefulWidget {
  const Joystick({super.key, required this.onChanged, this.size = 112});

  final ValueChanged<Offset> onChanged;
  final double size;

  @override
  State<Joystick> createState() => _JoystickState();
}

class _JoystickState extends State<Joystick> {
  Offset _knob = Offset.zero;

  void _set(Offset local) {
    final r = widget.size / 2;
    var v = (local - Offset(r, r)) / r;
    if (v.distance > 1) v = v / v.distance;
    setState(() => _knob = v);
    widget.onChanged(v);
  }

  void _release() {
    setState(() => _knob = Offset.zero);
    widget.onChanged(Offset.zero);
  }

  @override
  Widget build(BuildContext context) {
    final scheme = Theme.of(context).colorScheme;
    final r = widget.size / 2, knob = widget.size * 0.4;
    return Semantics(
      label: AppLocalizations.of(context).previewJoystick,
      child: GestureDetector(
        behavior: HitTestBehavior.opaque,
        onPanStart: (d) => _set(d.localPosition),
        onPanUpdate: (d) => _set(d.localPosition),
        onPanEnd: (_) => _release(),
        onPanCancel: _release,
        child: SizedBox.square(
          dimension: widget.size,
          child: Stack(
            children: [
              Positioned.fill(
                child: DecoratedBox(
                  decoration: BoxDecoration(
                    shape: BoxShape.circle,
                    color: scheme.surface.withValues(alpha: 0.6),
                    border: Border.all(color: scheme.outline),
                  ),
                ),
              ),
              Positioned(
                left: r + _knob.dx * (r - knob / 2) - knob / 2,
                top: r + _knob.dy * (r - knob / 2) - knob / 2,
                child: Container(
                  width: knob,
                  height: knob,
                  decoration: BoxDecoration(shape: BoxShape.circle, color: scheme.primary.withValues(alpha: 0.85)),
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }
}
