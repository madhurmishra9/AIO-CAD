// SPDX-License-Identifier: GPL-3.0-or-later
// The Draft-mode workspace widgets: the drawing with its input and overlay, the command bar
// (prompt, options, typed input, toggles, cursor readout) and the Draw tool buttons.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind, kPrimaryButton;
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/units.dart';
import 'draft_controller.dart';
import 'overlay.dart';
import 'tools.dart';

/// The drawing: pointer input for the tools, the overlay, and the touch loupe.
class DraftViewport extends StatefulWidget {
  const DraftViewport({
    super.key,
    required this.draft,
    required this.viewport,
    this.offsetCursor = false,
    this.onPointerDown,
  });

  final DraftController draft;
  final AiocadViewportController viewport;

  /// Called on every press in the drawing (the screen hands focus back to the command line).
  final VoidCallback? onPointerDown;

  /// Touch: aim 90 logical pixels (about 15 mm) above the finger, so it doesn't hide the point.
  final bool offsetCursor;

  @override
  State<DraftViewport> createState() => _DraftViewportState();
}

class _DraftViewportState extends State<DraftViewport> {
  static const _offset = Offset(0, -90);
  static const _loupeSize = Size(120, 120);

  final _touches = <int, Offset>{};

  /// A one-finger touch that will place a point when lifted (cancelled by a second finger).
  int? _aiming;
  Offset? _aimAt;
  bool _mouseInside = false;

  DraftController get d => widget.draft;

  Offset _aimPoint(Offset finger) => widget.offsetCursor ? finger + _offset : finger;

  void _down(PointerDownEvent e) {
    widget.onPointerDown?.call();
    if (e.kind == PointerDeviceKind.mouse) {
      d.aperture = 12;
      if (e.buttons == kPrimaryButton && d.tool != null) d.click(e.localPosition);
      return;
    }
    d.aperture = 20;
    _touches[e.pointer] = e.localPosition;
    if (_touches.length == 1 && d.tool != null) {
      _aiming = e.pointer;
      _aimAt = _aimPoint(e.localPosition);
      d.hover(_aimAt!);
    } else {
      _aiming = null; // two fingers: pan and zoom
    }
    setState(() {});
  }

  void _move(PointerMoveEvent e) {
    if (e.kind == PointerDeviceKind.mouse) {
      d.hover(e.localPosition);
      return;
    }
    _touches[e.pointer] = e.localPosition;
    if (_aiming == e.pointer) {
      setState(() => _aimAt = _aimPoint(e.localPosition));
      d.hover(_aimAt!);
    }
  }

  void _up(PointerUpEvent e) {
    if (e.kind == PointerDeviceKind.mouse) return;
    _touches.remove(e.pointer);
    if (_aiming == e.pointer) {
      _aiming = null;
      d.click(_aimPoint(e.localPosition));
    }
    setState(() {});
  }

  void _cancel(PointerCancelEvent e) {
    _touches.remove(e.pointer);
    if (_aiming == e.pointer) _aiming = null;
    setState(() {});
  }

  @override
  Widget build(BuildContext context) {
    final fg = Theme.of(context).colorScheme.onSurface;
    return ListenableBuilder(
      listenable: Listenable.merge([d, widget.viewport.view2d]),
      builder: (context, _) {
        final aimAt = _aiming == null ? null : _aimAt;
        return MouseRegion(
          cursor: d.tool != null ? SystemMouseCursors.precise : MouseCursor.defer,
          onEnter: (_) => setState(() => _mouseInside = true),
          onExit: (_) => setState(() => _mouseInside = false),
          onHover: (e) => d.hover(e.localPosition),
          child: Listener(
            onPointerDown: _down,
            onPointerMove: _move,
            onPointerUp: _up,
            onPointerCancel: _cancel,
            child: Stack(
              fit: StackFit.expand,
              children: [
                AiocadViewport(key: const Key('viewport'), controller: widget.viewport, oneFingerPans: d.tool == null),
                IgnorePointer(
                  child: CustomPaint(
                    painter: DraftOverlayPainter(
                      draft: d,
                      view: widget.viewport.view2d.value,
                      colour: fg,
                      crosshair: _mouseInside && d.tool != null,
                    ),
                  ),
                ),
                if (aimAt != null) ...[
                  // The loupe sits above the aim point, magnifying it.
                  Positioned(
                    left: aimAt.dx - _loupeSize.width / 2,
                    top: aimAt.dy - _loupeSize.height - 24,
                    child: IgnorePointer(
                      child: RawMagnifier(
                        size: _loupeSize,
                        magnificationScale: 2.5,
                        focalPointOffset: Offset(0, _loupeSize.height / 2 + 24),
                        decoration: MagnifierDecoration(
                          shape: CircleBorder(side: BorderSide(color: fg.withValues(alpha: 0.5), width: 2)),
                        ),
                      ),
                    ),
                  ),
                ],
              ],
            ),
          ),
        );
      },
    );
  }
}

/// The prompt line, the tool's options, the typed input and the snap and tracking toggles.
class CommandBar extends StatefulWidget {
  const CommandBar({
    super.key,
    required this.draft,
    required this.units,
    required this.focus,
    required this.text,
    this.compact = false,
  });

  final DraftController draft;
  final String units;
  final FocusNode focus;
  final TextEditingController text;

  /// Phones: the input field shows only when the keyboard toggle is on.
  final bool compact;

  @override
  State<CommandBar> createState() => _CommandBarState();
}

class _CommandBarState extends State<CommandBar> {
  bool _keyboard = false;

  DraftController get d => widget.draft;
  TextEditingController get _text => widget.text;

  void _submit(String value) {
    if (d.submit(value)) _text.clear();
    widget.focus.requestFocus();
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    return ListenableBuilder(
      listenable: d,
      builder: (context, _) {
        final tool = d.tool;
        final message = d.message;
        final at = d.effective;
        final showField = !widget.compact || _keyboard;
        return Material(
          color: theme.colorScheme.surfaceContainer,
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                Row(
                  children: [
                    Expanded(
                      child: Text(
                        message ?? (tool == null ? l.promptCommand : '${tool.name}: ${tool.prompt}'),
                        key: const Key('prompt'),
                        style: message != null ? TextStyle(color: theme.colorScheme.error) : null,
                        overflow: TextOverflow.ellipsis,
                      ),
                    ),
                    for (final o in tool?.options ?? const <ToolOption>[])
                      Padding(
                        padding: const EdgeInsets.only(left: 4),
                        child: ActionChip(
                          key: Key('option-${o.keyword}'),
                          visualDensity: VisualDensity.compact,
                          label: Text(o.label),
                          onPressed: () => d.submit(o.keyword),
                        ),
                      ),
                    if (tool != null) ...[
                      IconButton(
                        key: const Key('finishTool'),
                        tooltip: l.finishTool,
                        visualDensity: VisualDensity.compact,
                        icon: const Icon(Icons.check),
                        onPressed: d.enter,
                      ),
                      IconButton(
                        key: const Key('cancelTool'),
                        tooltip: l.cancelTool,
                        visualDensity: VisualDensity.compact,
                        icon: const Icon(Icons.close),
                        onPressed: d.escape,
                      ),
                    ],
                  ],
                ),
                Row(
                  children: [
                    if (showField)
                      Expanded(
                        child: TextField(
                          key: const Key('commandField'),
                          controller: _text,
                          focusNode: widget.focus,
                          autocorrect: false,
                          enableSuggestions: false,
                          textInputAction: TextInputAction.done,
                          decoration: InputDecoration(
                            isDense: true,
                            hintText: l.commandBarHint,
                            semanticCounterText: l.commandBar,
                            prefixText: '› ',
                          ),
                          onSubmitted: _submit,
                        ),
                      )
                    else
                      Expanded(
                        child: Text(
                          l.cursorAt(formatLength(at.x, widget.units), formatLength(at.y, widget.units)),
                          key: const Key('cursorReadout'),
                          style: theme.textTheme.bodySmall,
                        ),
                      ),
                    if (widget.compact)
                      IconButton(
                        key: const Key('keyboardToggle'),
                        tooltip: l.keyboard,
                        isSelected: _keyboard,
                        icon: const Icon(Icons.keyboard_outlined),
                        onPressed: () {
                          setState(() => _keyboard = !_keyboard);
                          if (_keyboard) {
                            WidgetsBinding.instance.addPostFrameCallback((_) => widget.focus.requestFocus());
                          }
                        },
                      ),
                    _Toggle(
                      keyName: 'osnap',
                      icon: Icons.my_location,
                      tooltip: l.snapToggle,
                      on: d.osnap,
                      onChanged: (v) => d.toggle(osnap: v),
                    ),
                    _Toggle(
                      keyName: 'ortho',
                      icon: Icons.square_foot,
                      tooltip: l.orthoToggle,
                      on: d.ortho,
                      onChanged: (v) => d.toggle(ortho: v),
                    ),
                    _Toggle(
                      keyName: 'polar',
                      icon: Icons.track_changes,
                      tooltip: l.polarToggle,
                      on: d.polar,
                      onChanged: (v) => d.toggle(polar: v),
                    ),
                    _Toggle(
                      keyName: 'gridSnap',
                      icon: Icons.grid_4x4,
                      tooltip: l.gridSnapToggle,
                      on: d.gridSnap,
                      onChanged: (v) => d.toggle(gridSnap: v),
                    ),
                    if (showField && !widget.compact)
                      SizedBox(
                        width: 170,
                        child: Text(
                          l.cursorAt(formatLength(at.x, widget.units), formatLength(at.y, widget.units)),
                          key: const Key('cursorReadout'),
                          textAlign: TextAlign.end,
                          style: theme.textTheme.bodySmall,
                        ),
                      ),
                  ],
                ),
              ],
            ),
          ),
        );
      },
    );
  }
}

class _Toggle extends StatelessWidget {
  const _Toggle({
    required this.keyName,
    required this.icon,
    required this.tooltip,
    required this.on,
    required this.onChanged,
  });

  final String keyName;
  final IconData icon;
  final String tooltip;
  final bool on;
  final ValueChanged<bool> onChanged;

  @override
  Widget build(BuildContext context) => IconButton(
    key: Key('toggle-$keyName'),
    tooltip: tooltip,
    isSelected: on,
    visualDensity: VisualDensity.compact,
    icon: Icon(icon),
    onPressed: () => onChanged(!on),
  );
}

/// The Draw tools, with labels and tooltips naming their aliases.
List<({DraftToolKind kind, IconData icon, String label, String tip})> drawTools(AppLocalizations l) => [
  (kind: DraftToolKind.line, icon: Icons.horizontal_rule, label: l.toolLine, tip: l.toolLineTip),
  (kind: DraftToolKind.polyline, icon: Icons.polyline_outlined, label: l.toolPolyline, tip: l.toolPolylineTip),
  (kind: DraftToolKind.circle, icon: Icons.circle_outlined, label: l.toolCircle, tip: l.toolCircleTip),
  (kind: DraftToolKind.arc, icon: Icons.architecture, label: l.toolArc, tip: l.toolArcTip),
  (kind: DraftToolKind.rectangle, icon: Icons.rectangle_outlined, label: l.toolRectangle, tip: l.toolRectangleTip),
  (kind: DraftToolKind.point, icon: Icons.scatter_plot_outlined, label: l.toolPoint, tip: l.toolPointTip),
  (kind: DraftToolKind.text, icon: Icons.text_fields, label: l.toolText, tip: l.toolTextTip),
];

/// The toggle keys, which work whatever has focus (they type nothing): F3 object snap, F8
/// ortho, F9 grid snap, F10 polar tracking.
KeyEventResult draftToggleKey(DraftController d, KeyEvent e) {
  if (e is! KeyDownEvent) return KeyEventResult.ignored;
  final k = e.logicalKey;
  if (k == LogicalKeyboardKey.f3) {
    d.toggle(osnap: !d.osnap);
  } else if (k == LogicalKeyboardKey.f8) {
    d.toggle(ortho: !d.ortho);
  } else if (k == LogicalKeyboardKey.f9) {
    d.toggle(gridSnap: !d.gridSnap);
  } else if (k == LogicalKeyboardKey.f10) {
    d.toggle(polar: !d.polar);
  } else {
    return KeyEventResult.ignored;
  }
  return KeyEventResult.handled;
}

/// Keys over the drawing when no text field has focus: Esc cancels, Enter finishes, and typing
/// moves to the command line, carrying the character over once the field has focus.
KeyEventResult draftKey(DraftController d, KeyEvent e, FocusNode commandField, TextEditingController text) {
  if (e is! KeyDownEvent) return KeyEventResult.ignored;
  final k = e.logicalKey;
  if (k == LogicalKeyboardKey.escape) {
    d.escape();
    return KeyEventResult.handled;
  }
  if (k == LogicalKeyboardKey.enter || k == LogicalKeyboardKey.numpadEnter) {
    d.enter();
    return KeyEventResult.handled;
  }
  final ch = e.character;
  final hw = HardwareKeyboard.instance;
  if (commandField.context != null &&
      ch != null &&
      ch.length == 1 &&
      RegExp(r'[A-Za-z0-9@.,<\-+(]').hasMatch(ch) &&
      !hw.isControlPressed &&
      !hw.isMetaPressed &&
      !hw.isAltPressed) {
    commandField.requestFocus();
    // After the field has its input connection, or the platform's state would replace ours.
    WidgetsBinding.instance.addPostFrameCallback((_) {
      final t = text.text + ch;
      text.value = TextEditingValue(
        text: t,
        selection: TextSelection.collapsed(offset: t.length),
      );
    });
    return KeyEventResult.handled;
  }
  return KeyEventResult.ignored;
}
