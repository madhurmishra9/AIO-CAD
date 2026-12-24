// SPDX-License-Identifier: GPL-3.0-or-later
// Three fingers to undo and redo, and a right click or long press that opens a row's menu (M8).
import 'package:flutter/gestures.dart' show PointerDeviceKind;
import 'package:flutter/services.dart';
import 'package:material_ui/material_ui.dart';

/// Three fingers moved left over [child] undo, to the right redo: once each time they are put down. The
/// view under it doesn't pan with three fingers.
class ThreeFingerUndo extends StatefulWidget {
  const ThreeFingerUndo({super.key, required this.onUndo, required this.onRedo, required this.child});

  /// Null: there is nothing to undo or redo.
  final VoidCallback? onUndo, onRedo;
  final Widget child;

  @override
  State<ThreeFingerUndo> createState() => _ThreeFingerUndoState();
}

class _ThreeFingerUndoState extends State<ThreeFingerUndo> {
  static const _far = 60.0; // logical pixels

  final _from = <int, Offset>{}, _to = <int, Offset>{};
  bool _done = false;

  void _down(PointerDownEvent e) {
    if (e.kind != PointerDeviceKind.touch) return;
    if (_to.isEmpty) _done = false;
    _to[e.pointer] = e.position;
    _from
      ..clear()
      ..addAll(_to); // measured from where they are when the last one comes down
  }

  void _move(PointerMoveEvent e) {
    if (!_to.containsKey(e.pointer)) return;
    _to[e.pointer] = e.position;
    if (_done || _to.length != 3) return;
    final moved = [for (final i in _to.keys) _to[i]! - _from[i]!];
    final left = moved.every((m) => m.dx < -_far), right = moved.every((m) => m.dx > _far);
    if (!(left || right) || moved.any((m) => m.dy.abs() > m.dx.abs())) return;
    _done = true;
    final act = left ? widget.onUndo : widget.onRedo;
    if (act == null) return;
    HapticFeedback.mediumImpact();
    act();
  }

  void _up(PointerEvent e) => _to.remove(e.pointer);

  @override
  Widget build(BuildContext context) =>
      Listener(onPointerDown: _down, onPointerMove: _move, onPointerUp: _up, onPointerCancel: _up, child: widget.child);
}

/// A row with a [PopupMenuButton]: a right click or a long press anywhere on it opens that menu.
class RowMenu extends StatelessWidget {
  const RowMenu({super.key, this.before, required this.child});

  /// Shows what has the menu, where only the one that shows has it.
  final VoidCallback? before;
  final Widget child;

  void _open(BuildContext context) {
    before?.call();
    WidgetsBinding.instance
      ..addPostFrameCallback((_) => context.mounted ? _show(context) : null)
      ..scheduleFrame();
  }

  static void _show(BuildContext context) {
    void visit(Element e) {
      if (e case StatefulElement(state: final PopupMenuButtonState<Object?> menu)) return menu.showButtonMenu();
      e.visitChildren(visit);
    }

    (context as Element).visitChildren(visit);
  }

  @override
  Widget build(BuildContext context) => GestureDetector(
    // The menu button in the row says the same.
    excludeFromSemantics: true,
    onSecondaryTap: () => _open(context),
    onLongPress: () {
      Feedback.forLongPress(context);
      _open(context);
    },
    child: child,
  );
}

/// The least size of a button: 48 for fingers; on desktops the theme is denser.
double tapSize(BuildContext context) => 48 + Theme.of(context).visualDensity.baseSizeAdjustment.dy;

/// A menu at [global]. An item's [run] is called once the menu is closed.
typedef MenuEntry = ({String key, IconData? icon, String text, String? keys, VoidCallback? run});

Future<void> showMenuAt(BuildContext context, Offset global, List<List<MenuEntry>> groups) async {
  final overlay = Overlay.of(context).context.findRenderObject()! as RenderBox;
  final shown = groups.where((g) => g.isNotEmpty).toList();
  final phone = overlay.size.shortestSide < 600; // no keyboard, as a rule, and fingers
  if (shown.isEmpty) return;
  final chosen = await showMenu<VoidCallback>(
    context: context,
    position: RelativeRect.fromRect(overlay.globalToLocal(global) & Size.zero, Offset.zero & overlay.size),
    items: [
      for (final (i, group) in shown.indexed) ...[
        if (i > 0) const PopupMenuDivider(),
        for (final e in group)
          PopupMenuItem(
            key: Key('here-${e.key}'),
            value: e.run,
            enabled: e.run != null,
            height: phone ? 48 : 40,
            child: Row(
              children: [
                SizedBox(width: 32, child: e.icon == null ? null : Icon(e.icon, size: 20)),
                Expanded(child: Text(e.text)),
                if (e.keys case final keys? when !phone)
                  Padding(
                    padding: const EdgeInsets.only(left: 24),
                    child: Text(keys, style: Theme.of(context).textTheme.bodySmall),
                  ),
              ],
            ),
          ),
      ],
    ],
  );
  chosen?.call();
}
