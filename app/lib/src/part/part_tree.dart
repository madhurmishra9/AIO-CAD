// SPDX-License-Identifier: GPL-3.0-or-later
// The part's bodies and the steps that make them, in order: change, rename, suppress, delete and
// move them, and the rollback bar. Each is one undo step.
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/workspace.dart';
import '../ui/dialogs.dart';
import '../ui/dxf_ui.dart';
import '../ui/gestures.dart';
import 'feature_editor.dart' show FeatureKind;
import 'feature_ui.dart' show featureIcon;
import 'part_controller.dart';

IconData stepIcon(String type) => switch (type) {
  'sketch' => Icons.draw_outlined,
  _ => featureIcon(FeatureKind.values.byName(type)),
};

enum _Action { edit, rename, dxf, suppress, rollTo, delete }

class PartTree extends StatefulWidget {
  const PartTree({super.key, required this.session, required this.part, required this.workspace, this.onEdit});

  final DocumentSession session;
  final PartController part;
  final Workspace workspace;

  /// Called when something is opened for editing in the view (a sheet over it closes).
  final VoidCallback? onEdit;

  @override
  State<PartTree> createState() => _PartTreeState();
}

class _PartTreeState extends State<PartTree> {
  /// Why the last change was refused. Here, as a sheet would cover a message below.
  String? _refused;

  DocumentSession get _s => widget.session;
  AiocadDocument get _doc => _s.document;

  void _try(void Function() change) {
    String? refused;
    try {
      change();
    } on AiocadCoreException catch (e) {
      refused = e.message;
    }
    if (mounted) setState(() => _refused = refused);
  }

  /// The steps with the rollback bar (0) where it is.
  List<int> get _rows {
    final steps = _doc.steps, bar = steps.indexOf(_doc.rollback);
    return steps..insert(bar < 0 ? steps.length : bar, 0);
  }

  void _moved(List<int> rows, int from, int to) {
    final l = AppLocalizations.of(context);
    final row = rows[from];
    final next = [...rows]
      ..removeAt(from)
      ..insert(to, row);
    int stepAfter(int row) => next.skip(next.indexOf(row) + 1).firstWhere((s) => s != 0, orElse: () => 0);
    _try(() {
      _s.edit(row == 0 ? l.opRollback : l.opMoveStep(_s.nameOf(row)), () {
        if (row != 0) _doc.moveStep(row, before: stepAfter(row));
        _doc.rollTo(stepAfter(0)); // a step dropped just below the bar stays below it
      });
    });
  }

  Future<void> _act(_Action action, int step) async {
    final l = AppLocalizations.of(context);
    final name = _s.nameOf(step);
    switch (action) {
      case _Action.edit:
        widget.onEdit?.call();
        if (_doc.entityType(step) == 'sketch') {
          _s.sketch = step;
        } else {
          widget.part.editor.open(step, l.opEditFeature(name));
        }
      case _Action.rename:
        final text = await askText(context, title: l.rename, initial: name, action: l.rename);
        if (text != null && text != name && _doc.exists(step)) _try(() => _s.rename(l.opRename, step, text));
      case _Action.dxf:
        await exportSketchDxf(context, widget.workspace, _s, step);
      case _Action.suppress:
        final off = !_doc.getBool(step, 'suppressed');
        _try(() => _s.edit(off ? l.opSuppress(name) : l.opUnsuppress(name), () => _doc.setBool(step, 'suppressed', off)));
      case _Action.rollTo:
        _try(() => _s.edit(l.opRollback, () => _doc.rollTo(step)));
      case _Action.delete:
        final others = [
          for (final id in _doc.stepsWith(step))
            if (id != step) _s.nameOf(id),
        ];
        if (others.isNotEmpty) {
          final sure = await showDialog<bool>(
            context: context,
            builder: (context) => AlertDialog(
              title: Text(l.deleteWhat(name)),
              content: Text(l.deleteStepWith(others.join(', '))),
              actions: [
                TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
                FilledButton(
                  key: const Key('deleteStep'),
                  onPressed: () => Navigator.of(context).pop(true),
                  child: Text(l.delete),
                ),
              ],
            ),
          );
          if (sure != true || !_doc.exists(step)) return;
        }
        _try(() => _s.remove(l.opDelete(name), step));
    }
  }

  @override
  Widget build(BuildContext context) => ListenableBuilder(
    listenable: Listenable.merge([_s, widget.part, widget.part.editor]),
    builder: (context, _) => _doc.isDisposed ? const SizedBox() : _tree(context),
  );

  Widget _tree(BuildContext context) {
    final l = AppLocalizations.of(context);
    final theme = Theme.of(context);
    final steps = _doc.steps;
    if (steps.isEmpty && _s.meshes.isEmpty) {
      return ListView(padding: const EdgeInsets.all(16), children: [Text(l.noObjects)]);
    }
    final rows = _rows;
    Widget heading(String text) => Padding(
      padding: const EdgeInsets.fromLTRB(16, 12, 16, 4),
      child: Text(text, style: theme.textTheme.labelMedium),
    );
    return ReorderableListView.builder(
      key: const Key('objectsPanel'),
      buildDefaultDragHandles: false,
      header: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          if (_s.bodies.isNotEmpty) heading(l.treeBodies),
          for (final id in _s.bodies) _body(l, id),
          if (_s.meshes.isNotEmpty) heading(l.treeMeshes),
          for (final id in _s.meshes) _body(l, id),
          heading(l.treeSteps),
          if (_refused case final refused?)
            Padding(
              padding: const EdgeInsets.fromLTRB(16, 4, 16, 8),
              child: Text(
                refused,
                key: const Key('treeRefused'),
                style: theme.textTheme.bodySmall?.copyWith(color: theme.colorScheme.error),
              ),
            ),
        ],
      ),
      itemCount: rows.length,
      onReorderItem: (from, to) => _moved(rows, from, to),
      itemBuilder: (context, i) => rows[i] == 0 ? _bar(l, theme, i) : _step(l, theme, rows[i], i),
    );
  }

  Widget _eye(int id) {
    final l = AppLocalizations.of(context);
    final on = _doc.getBool(id, 'visible'), name = _s.nameOf(id);
    return IconButton(
      key: Key('visible-$id'),
      visualDensity: VisualDensity.compact,
      tooltip: on ? l.opHide(name) : l.opShow(name),
      icon: Icon(on ? Icons.visibility_outlined : Icons.visibility_off_outlined),
      onPressed: () => _try(() => _s.edit(on ? l.opHide(name) : l.opShow(name), () => _doc.setBool(id, 'visible', !on))),
    );
  }

  Widget _body(AppLocalizations l, int id) {
    final layer = _doc.getRef(id, 'layer').id;
    final problem = widget.part.state.meshProblems[id];
    return ListTile(
      key: Key('object-$id'),
      contentPadding: const EdgeInsets.only(left: 16, right: 4),
      selected: id == _s.selected,
      leading: CircleAvatar(radius: 10, backgroundColor: colourOf(_s.displayColour(id))),
      title: Text(_s.nameOf(id), overflow: TextOverflow.ellipsis),
      subtitle: problem != null
          ? Text(problem, style: TextStyle(color: Theme.of(context).colorScheme.error))
          : Text(_doc.exists(layer) ? _s.nameOf(layer) : ''),
      onTap: () => _s.selected = id,
      trailing: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          _eye(id),
          IconButton(
            tooltip: l.deleteWhat(_s.nameOf(id)),
            icon: const Icon(Icons.delete_outline),
            onPressed: () => _try(() => _s.remove(l.opDelete(_s.nameOf(id)), id)),
          ),
        ],
      ),
    );
  }

  Widget _handle(int index) => ReorderableDragStartListener(
    index: index,
    child: const MouseRegion(
      cursor: SystemMouseCursors.grab,
      child: Padding(padding: EdgeInsets.all(8), child: Icon(Icons.drag_handle)),
    ),
  );

  Widget _step(AppLocalizations l, ThemeData theme, int id, int index) {
    final type = _doc.entityType(id), name = _s.nameOf(id);
    final state = widget.part.state.step(id);
    final suppressed = _doc.getBool(id, 'suppressed');
    final after = index > _rows.indexOf(0);
    final failed = state?.status == StepStatus.failed && !suppressed && !after;
    final message = suppressed
        ? l.stepSuppressed
        : after
        ? ''
        : state?.message ?? '';
    final off = suppressed || after;
    final colour = failed ? theme.colorScheme.error : (off ? theme.disabledColor : null);
    return RowMenu(
      key: ValueKey(id),
      child: ListTile(
      key: Key('step-row-$id'),
      contentPadding: const EdgeInsets.only(left: 16, right: 4),
      horizontalTitleGap: 12,
      selected: id == _s.selected || id == widget.part.editor.step,
      leading: Icon(failed ? Icons.error_outline : stepIcon(type), color: colour),
      title: Text(name, overflow: TextOverflow.ellipsis, style: colour == null ? null : TextStyle(color: colour)),
      subtitle: message.isEmpty
          ? null
          : Text(message, key: Key('step-message-$id'), style: failed ? TextStyle(color: theme.colorScheme.error) : null),
      onTap: () => _s.selected = id,
      trailing: Row(
        mainAxisSize: MainAxisSize.min,
        children: [
          if (type == 'sketch') _eye(id),
          PopupMenuButton<_Action>(
            key: Key('step-menu-$id'),
            tooltip: l.stepMenu(name),
            onSelected: (a) => _act(a, id),
            itemBuilder: (_) => [
              if (!off) _item(_Action.edit, type == 'sketch' ? l.editSketch : l.editFeature),
              _item(_Action.rename, l.rename),
              if (type == 'sketch') _item(_Action.dxf, l.exportSketchDxf),
              _item(_Action.suppress, suppressed ? l.unsuppress : l.suppress),
              _item(_Action.rollTo, l.rollBackBefore),
              _item(_Action.delete, l.delete),
            ],
          ),
          _handle(index),
        ],
      ),
      ),
    );
  }

  PopupMenuItem<_Action> _item(_Action a, String text) =>
      PopupMenuItem(key: Key('step-${a.name}'), value: a, child: Text(text));

  /// The rollback bar: what is below it isn't built.
  Widget _bar(AppLocalizations l, ThemeData theme, int index) {
    final down = _doc.rollback != 0;
    return Material(
      key: const Key('rollbackBar'),
      color: down ? theme.colorScheme.tertiaryContainer : theme.colorScheme.surfaceContainerHigh,
      child: Padding(
        padding: const EdgeInsets.only(left: 16, right: 4),
        child: Row(
          children: [
            Expanded(child: Text(down ? l.rollbackHere : l.rollbackEnd, style: theme.textTheme.bodySmall)),
            if (down)
              TextButton(
                key: const Key('rollToEnd'),
                onPressed: () => _try(() => _s.edit(l.opRollback, () => _doc.rollTo(0))),
                child: Text(l.rollToEnd),
              ),
            _handle(index),
          ],
        ),
      ),
    );
  }
}

/// Over the 3D view: a step that failed, and that part of the steps isn't shown.
class PartNotices extends StatelessWidget {
  const PartNotices({super.key, required this.part, required this.onStep});

  final PartController part;

  /// A failed step was tapped.
  final ValueChanged<int> onStep;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final scheme = Theme.of(context).colorScheme;
    return ListenableBuilder(
      listenable: Listenable.merge([part, part.editor, part.session]),
      builder: (context, _) {
        final s = part.session, doc = s.document;
        if (part.editor.active || doc.isDisposed || s.assembly != 0 && doc.steps.isEmpty) return const SizedBox();
        final failed = [
          for (final id in doc.steps)
            if (part.state.step(id) case final step? when step.status == StepStatus.failed) (id, step.message),
        ];
        return Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            if (doc.rollback != 0)
              InputChip(
                key: const Key('rolledBack'),
                backgroundColor: scheme.tertiaryContainer,
                avatar: const Icon(Icons.history),
                label: Text(l.rolledBackBefore(s.nameOf(doc.rollback))),
                deleteIcon: const Icon(Icons.close),
                deleteButtonTooltipMessage: l.rollToEnd,
                onPressed: () => s.edit(l.opRollback, () => doc.rollTo(0)),
                onDeleted: () => s.edit(l.opRollback, () => doc.rollTo(0)),
              ),
            if (s.unfinishedBuild && doc.rollback != 0)
              Card(
                key: const Key('unfinishedBuild'),
                child: Padding(
                  padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
                  child: Text(l.unfinishedBuild),
                ),
              ),
            if (failed.isNotEmpty)
              Card(
                color: scheme.errorContainer,
                child: InkWell(
                  key: const Key('partProblem'),
                  onTap: () => onStep(failed.first.$1),
                  child: Padding(
                    padding: const EdgeInsets.symmetric(horizontal: 12, vertical: 8),
                    child: Text(
                      failed.length == 1
                          ? l.stepProblem(s.nameOf(failed.first.$1), failed.first.$2)
                          : l.stepProblems(failed.length, s.nameOf(failed.first.$1), failed.first.$2),
                      style: TextStyle(color: scheme.onErrorContainer),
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
