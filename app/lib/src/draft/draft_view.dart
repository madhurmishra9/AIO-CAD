// SPDX-License-Identifier: GPL-3.0-or-later
// The Draft-mode workspace widgets: the drawing with its input and overlay, the command bar
// (prompt, options, typed input, toggles, cursor readout) and the Draw tool buttons.
import 'dart:async';
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/gestures.dart' show PointerDeviceKind, kPrimaryButton, kSecondaryButton;
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../ui/gestures.dart' show tapSize;
import '../model/session.dart' show DrawnOn;
import '../model/units.dart';
import 'constraint_ui.dart';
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
    this.onMenu,
  });

  final DraftController draft;
  final AiocadViewportController viewport;

  /// Called on every press in the drawing (the screen hands focus back to the command line).
  final VoidCallback? onPointerDown;

  /// A right click, or a long press that didn't move, in the view and on the screen.
  final void Function(Offset at, Offset global)? onMenu;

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

  /// Mouse: a left-button press that may become a grip drag or a selection box.
  bool _mouseDragging = false;
  Offset? _mouseDownAt;

  /// Touch with no point to place: a tap picks, a drag pans, a long press starts a box, and a
  /// press on a grip drags it.
  int? _touch;
  Offset? _touchDownAt;
  bool _touchDragging = false;
  Offset? _dragFrom; // where a mouse press placed the first point of a tool that takes drags
  bool _touchMoved = false;
  Timer? _longPress;

  DraftController get d => widget.draft;

  /// A finger hides the point under it; a pen doesn't.
  bool _pen = false;

  /// Where the right button went down. A drag with it pans.
  Offset? _rightDown;

  /// The long press began a selection box: without one, it opens the menu.
  bool _longPressed = false;

  Offset _aimPoint(Offset finger) => widget.offsetCursor && !_pen ? finger + _offset : finger;

  bool get _shift => HardwareKeyboard.instance.isShiftPressed;

  void _down(PointerDownEvent e) {
    widget.onPointerDown?.call();
    _rightDown = null;
    if (e.buttons == kSecondaryButton) {
      _rightDown = e.localPosition;
      return;
    }
    if (e.kind == PointerDeviceKind.mouse) {
      d.aperture = 12;
      if (e.buttons != kPrimaryButton) return;
      if (d.placesPoints) {
        d.click(e.localPosition);
        _dragFrom = d.tool?.drags ?? false ? e.localPosition : null;
      } else {
        _mouseDownAt = e.localPosition;
        _mouseDragging = d.beginDrag(e.localPosition);
        if (!_mouseDragging) d.click(e.localPosition, shift: _shift);
      }
      setState(() {});
      return;
    }
    _pen = e.kind == PointerDeviceKind.stylus || e.kind == PointerDeviceKind.invertedStylus;
    d.aperture = _pen ? 12 : 20;
    _touches[e.pointer] = e.localPosition;
    if (_touches.length > 1) {
      // Two fingers: pan and zoom; whatever one finger began is dropped.
      _aiming = null;
      _endTouch(cancel: true);
      setState(() {});
      return;
    }
    if (d.placesPoints) {
      _aiming = e.pointer;
      _aimAt = _aimPoint(e.localPosition);
      d.hover(_aimAt!);
    } else {
      _touch = e.pointer;
      _touchDownAt = e.localPosition;
      _touchMoved = _longPressed = false;
      _touchDragging = d.gripAt(e.localPosition) != null && d.beginDrag(e.localPosition);
      if (!_touchDragging) {
        _longPress = Timer(const Duration(milliseconds: 450), () {
          if (_touch != null && !_touchMoved && mounted) {
            Feedback.forLongPress(context);
            setState(() {
              _longPressed = true;
              _touchDragging = d.beginDrag(_touchDownAt!, forceBox: true);
            });
          }
        });
      }
    }
    setState(() {});
  }

  void _move(PointerMoveEvent e) {
    if (_rightDown case final from?) {
      if ((e.localPosition - from).distance > 6) _rightDown = null;
      return;
    }
    if (e.kind == PointerDeviceKind.mouse) {
      if (_mouseDragging) {
        d.dragTo(e.localPosition);
      } else {
        d.hover(e.localPosition);
      }
      return;
    }
    _touches[e.pointer] = e.localPosition;
    if (_aiming == e.pointer) {
      setState(() => _aimAt = _aimPoint(e.localPosition));
      d.hover(_aimAt!);
    } else if (_touch == e.pointer) {
      if ((e.localPosition - _touchDownAt!).distance > 10) _touchMoved = true;
      if (_touchDragging) d.dragTo(e.localPosition);
    }
  }

  void _up(PointerUpEvent e) {
    if (_rightDown != null) {
      _rightDown = null;
      widget.onMenu?.call(e.localPosition, e.position);
      return;
    }
    if (e.kind == PointerDeviceKind.mouse) {
      if (_dragFrom case final from?) {
        _dragFrom = null;
        if ((d.tool?.drags ?? false) && (e.localPosition - from).distance > 10) d.click(e.localPosition);
      }
      if (_mouseDragging) {
        _mouseDragging = false;
        // A press on nothing that didn't move: a click there (clears the selection).
        if (!d.endDrag(e.localPosition, shift: _shift)) d.click(_mouseDownAt ?? e.localPosition, shift: _shift);
        setState(() {});
      }
      return;
    }
    _touches.remove(e.pointer);
    if (_aiming == e.pointer) {
      _aiming = null;
      d.click(_aimPoint(e.localPosition));
    } else if (_touch == e.pointer) {
      final moved = _touchMoved;
      if (_longPressed && !moved) {
        if (_touchDragging) d.escapeDrag();
        widget.onMenu?.call(e.localPosition, e.position);
      } else if (_touchDragging) {
        if (!d.endDrag(e.localPosition)) d.click(e.localPosition);
      } else if (!moved) {
        d.click(e.localPosition);
      }
      _endTouch();
    }
    setState(() {});
  }

  void _endTouch({bool cancel = false}) {
    _longPress?.cancel();
    _longPress = null;
    if (cancel && _touchDragging) d.escapeDrag();
    _touch = null;
    _touchDragging = false;
  }

  void _cancel(PointerCancelEvent e) {
    _rightDown = null;
    _touches.remove(e.pointer);
    if (_aiming == e.pointer) _aiming = null;
    if (_touch == e.pointer) _endTouch(cancel: true);
    if (_mouseDragging) {
      _mouseDragging = false;
      d.escapeDrag();
    }
    setState(() {});
  }

  @override
  void dispose() {
    _longPress?.cancel();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final fg = Theme.of(context).colorScheme.onSurface;
    return ListenableBuilder(
      // The session too: the selection's grips move with undo and panel edits.
      listenable: Listenable.merge([d, widget.viewport.view2d, d.host.session]),
      builder: (context, _) {
        final aimAt = _aiming == null ? null : _aimAt;
        return MouseRegion(
          cursor: d.placesPoints || d.hotGrip != null ? SystemMouseCursors.precise : MouseCursor.defer,
          onEnter: (_) => setState(() => _mouseInside = true),
          onExit: (_) => setState(() => _mouseInside = false),
          // A pen near the screen, too: its snap shows before it touches.
          onHover: (e) {
            d.aperture = 12;
            d.hover(e.localPosition);
          },
          child: Listener(
            onPointerDown: _down,
            onPointerMove: _move,
            onPointerUp: _up,
            onPointerCancel: _cancel,
            child: Stack(
              fit: StackFit.expand,
              children: [
                AiocadViewport(
                  key: const Key('viewport'),
                  controller: widget.viewport,
                  oneFingerPans: !d.placesPoints && !_touchDragging && !_mouseDragging,
                ),
                IgnorePointer(
                  child: CustomPaint(
                    painter: DraftOverlayPainter(
                      draft: d,
                      view: widget.viewport.view2d.value,
                      colour: fg,
                      crosshair: _mouseInside && (d.placesPoints || d.hotGrip != null),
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

  DraftTool? _seen;

  @override
  void initState() {
    super.initState();
    d.addListener(_onTool);
  }

  @override
  void didUpdateWidget(CommandBar old) {
    super.didUpdateWidget(old);
    if (old.draft == widget.draft) return;
    old.draft.removeListener(_onTool);
    d.addListener(_onTool);
    _onTool();
  }

  @override
  void dispose() {
    d.removeListener(_onTool);
    super.dispose();
  }

  /// A tool that takes a text starts with its present value in the field, selected.
  void _onTool() {
    final t = d.tool;
    if (t == _seen) return;
    final before = _seen?.initialText;
    _seen = t;
    final initial = t?.initialText;
    if (initial != null) {
      _text.value = TextEditingValue(
        text: initial,
        selection: TextSelection(baseOffset: 0, extentOffset: initial.length),
      );
      if (!widget.compact || t!.focus) {
        WidgetsBinding.instance.addPostFrameCallback((_) {
          if (!mounted || d.tool != t) return;
          widget.focus.requestFocus();
          _text.selection = TextSelection(baseOffset: 0, extentOffset: _text.text.length);
        });
      }
    } else if (before != null) {
      _text.clear();
    }
  }

  void _submit(String value) {
    if (d.submit(value)) {
      if (d.tool?.initialText == null) _text.clear();
    } else {
      // Kept for correcting, selected so that typing something else replaces it.
      WidgetsBinding.instance.addPostFrameCallback(
        (_) => _text.selection = TextSelection(baseOffset: 0, extentOffset: _text.text.length),
      );
    }
    widget.focus.requestFocus();
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    return ListenableBuilder(
      listenable: Listenable.merge([d, d.host.session]), // the selection's constraints
      builder: (context, _) {
        final tool = d.tool;
        final message = d.message ?? d.notice;
        final rule = d.selectedRule;
        final constrain =
            rule != null || d.suggestions.isNotEmpty || d.dimensions.isNotEmpty || d.selectedDimension != null;
        final at = d.effective;
        final showField = !widget.compact || _keyboard || tool?.initialText != null;
        return Material(
          color: theme.colorScheme.surfaceContainer,
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 4),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.stretch,
              children: [
                if (tool?.info case final info?)
                  SelectableText(info, key: const Key('toolResult'), style: theme.textTheme.titleSmall),
                // At least as tall as its chips and buttons: were it to grow with them, the drawing would
                // shift under the pointer between two clicks.
                ConstrainedBox(
                  constraints: BoxConstraints(minHeight: tapSize(context)),
                  child: LayoutBuilder(
                    builder: (context, box) => Row(
                    children: [
                      Expanded(
                        child: Text(
                          message ??
                              (tool != null
                                  ? '${tool.name}: ${tool.prompt}'
                                  : rule != null
                                  ? l.promptRule(ruleLabel(l, ruleKind(d.host.session.document, rule)))
                                  : l.promptCommand),
                          key: const Key('prompt'),
                          style: d.message != null ? TextStyle(color: theme.colorScheme.error) : null,
                          overflow: TextOverflow.ellipsis,
                        ),
                      ),
                      if (constrain)
                        ConstrainedBox(
                          constraints: BoxConstraints(maxWidth: box.maxWidth * 0.75),
                          child: ConstrainBar(key: const Key('constrainBar'), draft: d),
                        ),
                      // Options scroll sideways when they don't fit (the Wall tool has six).
                      if (tool?.options case final options? when options.isNotEmpty)
                        ConstrainedBox(
                          constraints: BoxConstraints(maxWidth: math.max(0, box.maxWidth - 80) * 0.6),
                          child: ChipRow(
                            children: [
                              for (final o in options)
                                Padding(
                                  padding: const EdgeInsets.only(left: 4),
                                  child: ActionChip(
                                    key: Key('option-${o.keyword}'),
                                    label: Text(o.label),
                                    onPressed: () => d.submit(o.keyword),
                                  ),
                                ),
                            ],
                          ),
                        ),
                      if (tool != null) ...[
                        IconButton(
                          key: const Key('finishTool'),
                          tooltip: l.finishTool,
                          icon: const Icon(Icons.check),
                          onPressed: d.enter,
                        ),
                        IconButton(
                          key: const Key('cancelTool'),
                          tooltip: l.cancelTool,
                          icon: const Icon(Icons.close),
                          onPressed: d.escape,
                        ),
                      ],
                    ],
                  ),
                  ),
                ),
                // In a narrow column (a small window, or beside the 3D preview) the field keeps at
                // least 120 px: the cursor readout goes first, then the toggles scroll sideways.
                LayoutBuilder(
                  builder: (context, box) {
                    final toggles = [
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
                      _Toggle(
                        keyName: 'autoRules',
                        icon: Icons.add_link,
                        tooltip: l.autoToggle,
                        on: d.auto,
                        onChanged: (v) => d.toggle(auto: v),
                      ),
                    ];
                    final fixed = (widget.compact ? 48.0 : 0.0) + toggles.length * tapSize(context);
                    final readout = showField && !widget.compact && box.maxWidth - fixed - 170 >= 120;
                    final scroll = box.maxWidth - fixed < 120;
                    return Row(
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
                                isDense: tapSize(context) < 48,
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
                        if (scroll)
                          ConstrainedBox(
                            constraints: BoxConstraints(
                              maxWidth: math.max(0, box.maxWidth - 120 - (widget.compact ? 48 : 0)),
                            ),
                            child: SingleChildScrollView(
                              scrollDirection: Axis.horizontal,
                              child: Row(mainAxisSize: MainAxisSize.min, children: toggles),
                            ),
                          )
                        else
                          ...toggles,
                        if (readout)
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
                    );
                  },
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
    icon: Icon(icon),
    onPressed: () => onChanged(!on),
  );
}

typedef ToolEntry = ({DraftToolKind kind, IconData icon, String label, String tip});

/// The Draw tools, with labels and tooltips naming their aliases.
List<ToolEntry> drawTools(AppLocalizations l) => [
  (kind: DraftToolKind.line, icon: Icons.horizontal_rule, label: l.toolLine, tip: l.toolLineTip),
  (kind: DraftToolKind.polyline, icon: Icons.polyline_outlined, label: l.toolPolyline, tip: l.toolPolylineTip),
  (kind: DraftToolKind.circle, icon: Icons.circle_outlined, label: l.toolCircle, tip: l.toolCircleTip),
  (kind: DraftToolKind.arc, icon: Icons.architecture, label: l.toolArc, tip: l.toolArcTip),
  (kind: DraftToolKind.rectangle, icon: Icons.rectangle_outlined, label: l.toolRectangle, tip: l.toolRectangleTip),
  (kind: DraftToolKind.ellipse, icon: Icons.panorama_fish_eye, label: l.toolEllipse, tip: l.toolEllipseTip),
  (kind: DraftToolKind.spline, icon: Icons.gesture, label: l.toolSpline, tip: l.toolSplineTip),
  (kind: DraftToolKind.polygon, icon: Icons.hexagon_outlined, label: l.toolPolygon, tip: l.toolPolygonTip),
  (kind: DraftToolKind.slot, icon: Icons.crop_16_9, label: l.toolSlot, tip: l.toolSlotTip),
  (kind: DraftToolKind.point, icon: Icons.scatter_plot_outlined, label: l.toolPoint, tip: l.toolPointTip),
  (kind: DraftToolKind.text, icon: Icons.text_fields, label: l.toolText, tip: l.toolTextTip),
  (kind: DraftToolKind.hatch, icon: Icons.texture, label: l.toolHatch, tip: l.toolHatchTip),
  (kind: DraftToolKind.picture, icon: Icons.image_outlined, label: l.toolPicture, tip: l.toolPictureTip),
  (kind: DraftToolKind.link, icon: Icons.add_link, label: l.toolLink, tip: l.toolLinkTip),
  (kind: DraftToolKind.field, icon: Icons.input, label: l.toolField, tip: l.toolFieldTip),
];

/// The Annotate tools (dimensions).
List<ToolEntry> annotateTools(AppLocalizations l) => [
  (kind: DraftToolKind.dimLinear, icon: Icons.space_bar, label: l.toolDimLinear, tip: l.toolDimLinearTip),
  (kind: DraftToolKind.dimAligned, icon: Icons.call_made, label: l.toolDimAligned, tip: l.toolDimAlignedTip),
  (kind: DraftToolKind.dimAngular, icon: Icons.square_foot, label: l.toolDimAngular, tip: l.toolDimAngularTip),
  (kind: DraftToolKind.dimRadius, icon: Icons.adjust, label: l.toolDimRadius, tip: l.toolDimRadiusTip),
  (kind: DraftToolKind.dimDiameter, icon: Icons.blur_circular, label: l.toolDimDiameter, tip: l.toolDimDiameterTip),
  (kind: DraftToolKind.dimOrdinate, icon: Icons.straighten, label: l.toolDimOrdinate, tip: l.toolDimOrdinateTip),
];

/// A tool's icon: constraints have symbols of their own.
Widget toolIcon(ToolEntry t) => switch (ruleOfTool[t.kind]) {
  final rule? => RuleSymbol(rule, size: 24),
  null => Icon(t.icon),
};

/// The Constrain tools: geometric constraints and driving dimensions.
List<ToolEntry> constrainTools(AppLocalizations l) => [
  for (final (kind, command) in const [
    (DraftToolKind.ruleCoincident, 'GCCOINCIDENT, GCC'),
    (DraftToolKind.rulePointOnCurve, 'GCONCURVE, GCON'),
    (DraftToolKind.ruleMidpoint, 'GCMIDPOINT, GCMID'),
    (DraftToolKind.ruleHorizontal, 'GCHORIZONTAL, GCH'),
    (DraftToolKind.ruleVertical, 'GCVERTICAL, GCV'),
    (DraftToolKind.ruleParallel, 'GCPARALLEL, GCPAR'),
    (DraftToolKind.rulePerpendicular, 'GCPERPENDICULAR, GCPERP'),
    (DraftToolKind.ruleTangent, 'GCTANGENT, GCTAN'),
    (DraftToolKind.ruleEqual, 'GCEQUAL, GCEQ'),
    (DraftToolKind.ruleConcentric, 'GCCONCENTRIC, GCCON'),
    (DraftToolKind.ruleSymmetric, 'GCSYMMETRIC, GCSYM'),
    (DraftToolKind.ruleFixed, 'GCFIX, GCF'),
  ])
    (
      kind: kind,
      icon: Icons.link,
      label: ruleLabel(l, ruleOfTool[kind]!),
      tip: l.toolRuleTip(ruleLabel(l, ruleOfTool[kind]!), command),
    ),
  (
    kind: DraftToolKind.autoConstrain,
    icon: Icons.auto_fix_high,
    label: l.toolAutoConstrain,
    tip: l.toolAutoConstrainTip,
  ),
  (kind: DraftToolKind.driveLinear, icon: Icons.space_bar, label: l.toolDriveLinear, tip: l.toolDriveLinearTip),
  (kind: DraftToolKind.driveAligned, icon: Icons.call_made, label: l.toolDriveAligned, tip: l.toolDriveAlignedTip),
  (kind: DraftToolKind.driveAngular, icon: Icons.square_foot, label: l.toolDriveAngular, tip: l.toolDriveAngularTip),
  (kind: DraftToolKind.driveRadius, icon: Icons.adjust, label: l.toolDriveRadius, tip: l.toolDriveRadiusTip),
  (
    kind: DraftToolKind.driveDiameter,
    icon: Icons.blur_circular,
    label: l.toolDriveDiameter,
    tip: l.toolDriveDiameterTip,
  ),
];

/// The Measure tool.
List<ToolEntry> measureTools(AppLocalizations l) => [
  (kind: DraftToolKind.measure, icon: Icons.straighten, label: l.toolMeasure, tip: l.toolMeasureTip),
];

/// The tool groups of the rail and the phone sheet.
List<(String, List<ToolEntry>)> toolGroups(AppLocalizations l) => [
  (l.groupDraw, drawTools(l)),
  (l.groupModify, modifyTools(l)),
  (l.groupAnnotate, annotateTools(l)),
  (l.groupMeasure, measureTools(l)),
  (l.groupConstrain, constrainTools(l)),
];

/// The tools for drawing on a sketch: Draft's without what a sketch can't hold, and Project.
List<(String, List<ToolEntry>)> sketchToolGroups(AppLocalizations l) => [
  for (final (name, tools) in toolGroups(l))
    (
      name,
      [
        for (final t in tools)
          if (worksOn(t.kind, DrawnOn.sketch)) t,
        if (name == l.groupDraw)
          (kind: DraftToolKind.project, icon: Icons.vertical_align_bottom, label: l.toolProject, tip: l.toolProjectTip),
      ],
    ),
];

/// The tools for a sheet: views, and Draft's for what is drawn over them.
List<(String, List<ToolEntry>)> sheetToolGroups(AppLocalizations l) => [
  (
    l.groupViews,
    [
      (kind: DraftToolKind.partView, icon: Icons.view_in_ar_outlined, label: l.toolPartView, tip: l.toolPartViewTip),
      (
        kind: DraftToolKind.projectView,
        icon: Icons.flip_outlined,
        label: l.toolProjectView,
        tip: l.toolProjectViewTip,
      ),
      (
        kind: DraftToolKind.sectionView,
        icon: Icons.content_cut,
        label: l.toolSectionView,
        tip: l.toolSectionViewTip,
      ),
      (
        kind: DraftToolKind.drawingView,
        icon: Icons.picture_in_picture_outlined,
        label: l.toolDrawingView,
        tip: l.toolDrawingViewTip,
      ),
    ],
  ),
  (
    l.groupNotes,
    [
      (
        kind: DraftToolKind.viewDimensions,
        icon: Icons.auto_fix_high,
        label: l.toolViewDimensions,
        tip: l.toolViewDimensionsTip,
      ),
      (kind: DraftToolKind.leader, icon: Icons.north_west, label: l.toolLeader, tip: l.toolLeaderTip),
      (kind: DraftToolKind.holeNote, icon: Icons.adjust, label: l.toolHoleNote, tip: l.toolHoleNoteTip),
      (kind: DraftToolKind.centreMark, icon: Icons.gps_fixed, label: l.toolCentreMark, tip: l.toolCentreMarkTip),
      (kind: DraftToolKind.centreLine, icon: Icons.more_horiz, label: l.toolCentreLine, tip: l.toolCentreLineTip),
      (kind: DraftToolKind.table, icon: Icons.table_chart_outlined, label: l.toolTable, tip: l.toolTableTip),
    ],
  ),
  for (final (name, tools) in toolGroups(l))
    if ([
          for (final t in tools)
            if (worksOn(t.kind, DrawnOn.sheet)) t,
        ]
        case final here when here.isNotEmpty)
      (name, here),
];

/// Plan mode's Build tools (M3).
List<ToolEntry> buildTools(AppLocalizations l) => [
  (kind: DraftToolKind.wall, icon: Icons.view_agenda_outlined, label: l.toolWall, tip: l.toolWallTip),
  (kind: DraftToolKind.door, icon: Icons.door_front_door_outlined, label: l.toolDoor, tip: l.toolDoorTip),
  (kind: DraftToolKind.window, icon: Icons.window_outlined, label: l.toolWindow, tip: l.toolWindowTip),
  (kind: DraftToolKind.opening, icon: Icons.crop_portrait, label: l.toolOpening, tip: l.toolOpeningTip),
  (kind: DraftToolKind.column, icon: Icons.crop_square, label: l.toolColumn, tip: l.toolColumnTip),
  (kind: DraftToolKind.room, icon: Icons.meeting_room_outlined, label: l.toolRoom, tip: l.toolRoomTip),
  (kind: DraftToolKind.stair, icon: Icons.stairs_outlined, label: l.toolStair, tip: l.toolStairTip),
  (kind: DraftToolKind.slab, icon: Icons.rectangle_outlined, label: l.toolSlab, tip: l.toolSlabTip),
  (kind: DraftToolKind.beam, icon: Icons.horizontal_rule, label: l.toolBeam, tip: l.toolBeamTip),
  (kind: DraftToolKind.roof, icon: Icons.roofing, label: l.toolRoof, tip: l.toolRoofTip),
];

/// Plan mode's groups: Build, then Draft's Modify, Annotate (dimensions and text) and Measure.
List<(String, List<ToolEntry>)> planToolGroups(AppLocalizations l) => [
  (l.groupBuild, buildTools(l)),
  (l.groupFurnish, furnishTools(l)),
  (l.groupSite, siteTools(l)),
  (
    l.groupModify,
    [
      for (final t in modifyTools(l))
        if (const {
          DraftToolKind.move,
          DraftToolKind.copy,
          DraftToolKind.rotate,
          DraftToolKind.mirror,
          DraftToolKind.erase,
        }.contains(t.kind))
          t,
    ],
  ),
  (
    l.groupAnnotate,
    [
      (
        kind: DraftToolKind.autoDimensions,
        icon: Icons.straighten,
        label: l.toolAutoDimensions,
        tip: l.toolAutoDimensionsTip,
      ),
      ...annotateTools(l),
      for (final t in drawTools(l))
        if (t.kind == DraftToolKind.text) t,
    ],
  ),
  (l.groupMeasure, measureTools(l)),
];

/// Plan mode's Furnish tools (M3).
List<ToolEntry> furnishTools(AppLocalizations l) => [
  (kind: DraftToolKind.library, icon: Icons.chair_outlined, label: l.toolLibrary, tip: l.toolLibraryTip),
  (kind: DraftToolKind.symbols, icon: Icons.electrical_services, label: l.toolSymbols, tip: l.toolSymbolsTip),
  (kind: DraftToolKind.makeBlock, icon: Icons.widgets_outlined, label: l.toolMakeBlock, tip: l.toolMakeBlockTip),
];

/// Plan mode's Site tools (M3).
List<ToolEntry> siteTools(AppLocalizations l) => [
  (kind: DraftToolKind.plot, icon: Icons.landscape_outlined, label: l.toolPlot, tip: l.toolPlotTip),
  (kind: DraftToolKind.setbacks, icon: Icons.fit_screen_outlined, label: l.toolSetbacks, tip: l.toolSetbacksTip),
  (kind: DraftToolKind.picture, icon: Icons.image_outlined, label: l.toolPicture, tip: l.toolPictureTip),
  (kind: DraftToolKind.link, icon: Icons.add_link, label: l.toolLink, tip: l.toolLinkTip),
  (kind: DraftToolKind.north, icon: Icons.explore_outlined, label: l.toolNorth, tip: l.toolNorthTip),
];

/// The Modify tools.
List<ToolEntry> modifyTools(AppLocalizations l) => [
  (kind: DraftToolKind.move, icon: Icons.open_with, label: l.toolMove, tip: l.toolMoveTip),
  (kind: DraftToolKind.copy, icon: Icons.copy_all_outlined, label: l.toolCopy, tip: l.toolCopyTip),
  (kind: DraftToolKind.rotate, icon: Icons.rotate_right, label: l.toolRotate, tip: l.toolRotateTip),
  (kind: DraftToolKind.scale, icon: Icons.open_in_full, label: l.toolScale, tip: l.toolScaleTip),
  (kind: DraftToolKind.mirror, icon: Icons.flip, label: l.toolMirror, tip: l.toolMirrorTip),
  (kind: DraftToolKind.offset, icon: Icons.layers_outlined, label: l.toolOffset, tip: l.toolOffsetTip),
  (kind: DraftToolKind.trim, icon: Icons.content_cut, label: l.toolTrim, tip: l.toolTrimTip),
  (kind: DraftToolKind.extend, icon: Icons.east, label: l.toolExtend, tip: l.toolExtendTip),
  (kind: DraftToolKind.fillet, icon: Icons.rounded_corner, label: l.toolFillet, tip: l.toolFilletTip),
  (kind: DraftToolKind.chamfer, icon: Icons.change_history, label: l.toolChamfer, tip: l.toolChamferTip),
  (kind: DraftToolKind.array, icon: Icons.apps, label: l.toolArray, tip: l.toolArrayTip),
  (kind: DraftToolKind.breakAt, icon: Icons.commit, label: l.toolBreak, tip: l.toolBreakTip),
  (kind: DraftToolKind.join, icon: Icons.join_full, label: l.toolJoin, tip: l.toolJoinTip),
  (kind: DraftToolKind.matchProperties, icon: Icons.format_paint_outlined, label: l.toolMatch, tip: l.toolMatchTip),
  (kind: DraftToolKind.explode, icon: Icons.call_split, label: l.toolExplode, tip: l.toolExplodeTip),
  (kind: DraftToolKind.addVertex, icon: Icons.add_location_alt_outlined, label: l.toolAddVertex, tip: l.toolAddVertexTip),
  (
    kind: DraftToolKind.removeVertex,
    icon: Icons.wrong_location_outlined,
    label: l.toolRemoveVertex,
    tip: l.toolRemoveVertexTip,
  ),
  (kind: DraftToolKind.erase, icon: Icons.delete_outline, label: l.toolErase, tip: l.toolEraseTip),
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
      // What a tool filled in is replaced, as the selected text it is.
      final t = (text.text == d.tool?.initialText ? '' : text.text) + ch;
      text.value = TextEditingValue(
        text: t,
        selection: TextSelection.collapsed(offset: t.length),
      );
    });
    return KeyEventResult.handled;
  }
  return KeyEventResult.ignored;
}
