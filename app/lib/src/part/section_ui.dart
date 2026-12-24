// SPDX-License-Identifier: GPL-3.0-or-later
// The section view's button, the bar with its plane, and the handle the plane is dragged by.
import 'dart:math' as math;

import 'package:flutter/gestures.dart' show DragStartBehavior;
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/units.dart';
import '../ui/panels.dart' show ValueField;
import 'part_controller.dart';
import 'section_view.dart';

class SectionButton extends StatelessWidget {
  const SectionButton({super.key, required this.part});

  final PartController part;

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([part, part.section]),
    builder: (context, _) {
      final s = part.section;
      return IconButton(
        key: const Key('sectionView'),
        tooltip: AppLocalizations.of(context).sectionView,
        isSelected: s.active,
        style: IconButton.styleFrom(
          backgroundColor: s.active ? Theme.of(context).colorScheme.secondaryContainer : null,
        ),
        icon: const Icon(Icons.vertical_split_outlined),
        onPressed: s.active
            ? s.close
            : part.state.box == null
            ? null
            : s.open,
      );
    },
  );
}

/// Where the plane is, while the view is cut open.
class SectionBar extends StatelessWidget {
  const SectionBar({super.key, required this.part});

  final PartController part;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return ListenableBuilder(
      listenable: Listenable.merge([part, part.section, part.editor, part.session]),
      builder: (context, _) {
        final s = part.section;
        if (!s.active || part.editor.active || part.session.document.isDisposed) return const SizedBox();
        final units = part.session.units;
        return Card(
          key: const Key('sectionBar'),
          child: Padding(
            padding: const EdgeInsets.fromLTRB(12, 4, 4, 4),
            child: Column(
              mainAxisSize: MainAxisSize.min,
              crossAxisAlignment: CrossAxisAlignment.start,
              children: [
                Wrap(
                  spacing: 6,
                  crossAxisAlignment: WrapCrossAlignment.center,
                  children: [
                    for (final a in SectionAcross.values)
                      if (a != SectionAcross.face || s.across == a || s.face != null)
                        ChoiceChip(
                          key: Key('section-${a.name}'),
                          label: Text(a == SectionAcross.face ? l.sectionFace : a.name.toUpperCase()),
                          tooltip: a == SectionAcross.face ? l.sectionFaceTip : l.sectionAcross(a.name.toUpperCase()),
                          selected: s.across == a,
                          onSelected: (_) => s.cutAcross(a, flipped: s.flipped),
                        ),
                    SizedBox(
                      width: 116,
                      child: ValueField(
                        key: const Key('sectionPosition'),
                        label: l.sectionPosition,
                        value: formatLength(s.position, units),
                        suffix: unitSuffix(units),
                        numeric: true,
                        onCommit: (text) {
                          final v = parseLength(text, units);
                          if (v == null || v.abs() > 1e8) throw FormatException(l.notALength(text));
                          s.position = v;
                        },
                      ),
                    ),
                    IconButton(
                      key: const Key('sectionFlip'),
                      tooltip: l.sectionFlip,
                      icon: const Icon(Icons.flip),
                      onPressed: s.flip,
                    ),
                    IconButton(
                      key: const Key('sectionClose'),
                      tooltip: l.sectionClose,
                      icon: const Icon(Icons.close),
                      onPressed: s.close,
                    ),
                  ],
                ),
                if (part.state.sectionProblem case final why when why.isNotEmpty)
                  Padding(
                    padding: const EdgeInsets.only(bottom: 4),
                    child: Text(why, style: TextStyle(color: Theme.of(context).colorScheme.error)),
                  ),
              ],
            ),
          ),
        );
      },
    );
  }
}

/// Lies over the 3D view; its parent has the view's size.
class SectionHandle extends StatelessWidget {
  const SectionHandle({super.key, required this.part});

  final PartController part;

  static const _size = 44.0;

  @override
  Widget build(BuildContext context) {
    final s = part.section;
    return ListenableBuilder(
      listenable: Listenable.merge([s, part.editor, part.viewport.view3d]),
      builder: (context, _) {
        final camera = part.viewport.view3d.value;
        if (!s.active || part.editor.active || camera == null) return const SizedBox();
        final h = s.handle;
        final at = camera.project(h.at(s.position)), next = camera.project(h.at(s.position + 1));
        if (at == null) return const SizedBox();
        final way = (next ?? at) - at;
        final scheme = Theme.of(context).colorScheme;
        Offset here(Offset global) => (context.findRenderObject()! as RenderBox).globalToLocal(global);
        return Stack(
          children: [
            Positioned(
              left: at.dx - _size / 2,
              top: at.dy - _size / 2,
              child: GestureDetector(
                key: const Key('sectionHandle'),
                behavior: HitTestBehavior.opaque,
                dragStartBehavior: DragStartBehavior.down,
                onPanStart: (d) => s.beginDrag(here(d.globalPosition)),
                onPanUpdate: (d) => s.dragTo(here(d.globalPosition)),
                onPanEnd: (_) => s.endDrag(),
                onPanCancel: s.endDrag,
                child: SizedBox.square(
                  dimension: _size,
                  child: Center(
                    child: Container(
                      width: 28,
                      height: 28,
                      decoration: BoxDecoration(
                        color: scheme.tertiary,
                        shape: BoxShape.circle,
                        border: Border.all(color: scheme.onTertiary, width: 2),
                      ),
                      child: Transform.rotate(
                        angle: math.atan2(way.dy, way.dx),
                        child: Icon(Icons.swap_horiz, size: 18, color: scheme.onTertiary),
                      ),
                    ),
                  ),
                ),
              ),
            ),
          ],
        );
      },
    );
  }
}
