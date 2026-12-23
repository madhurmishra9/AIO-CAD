// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/workspace.dart';
import '../part/part_controller.dart';
import '../part/step_fields.dart';
import '../plan/plan_panels.dart';
import 'dialogs.dart';
import 'draft_panels.dart';

/// Tablet and desktop side panel: Properties, Objects, Layers, in Draft and Plan Variables,
/// and in Plan the room schedule.
class SidePanels extends StatelessWidget {
  const SidePanels({
    super.key,
    required this.session,
    required this.workspace,
    this.drafting = false,
    this.planning = false,
    this.part,
  });

  final DocumentSession session;
  final Workspace workspace;
  final bool drafting;
  final bool planning;
  final PartController? part;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return DefaultTabController(
      key: ValueKey((drafting, planning, session.sketch)),
      length: (drafting ? 4 : 3) + (planning ? 1 : 0),
      child: Column(
        children: [
          TabBar(
            // Four tabs share 300–340 px in Draft: tight padding, labels shrink to fit.
            labelPadding: drafting ? const EdgeInsets.symmetric(horizontal: 4) : null,
            tabs: [
              for (final (key, label) in [
                ('propertiesTab', l.properties),
                ('objectsTab', l.objects),
                ('layersTab', l.layers),
                if (drafting) ('variablesTab', l.variables),
                if (planning) ('roomsTab', l.rooms),
              ])
                Tab(
                  key: Key(key),
                  child: FittedBox(fit: BoxFit.scaleDown, child: Text(label, maxLines: 1)),
                ),
            ],
          ),
          Expanded(
            child: TabBarView(
              children: [
                if (drafting) DraftPropertiesPanel(session: session, part: part) else PropertiesPanel(session: session, part: part),
                if (drafting) DraftObjectsPanel(session: session) else ObjectsPanel(session: session),
                LayersPanel(session: session),
                if (drafting) VariablesPanel(session: session),
                if (planning) RoomSchedulePanel(session: session),
              ],
            ),
          ),
        ],
      ),
    );
  }
}

/// The selected body's properties and the numbers of the steps that made it, or a sketch's. Each
/// committed field is one undoable edit.
class PropertiesPanel extends StatelessWidget {
  const PropertiesPanel({super.key, required this.session, this.part});

  final DocumentSession session;
  final PartController? part;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session;
    final id = s.selected;
    if (id == null) {
      return ListView(
        padding: const EdgeInsets.all(16),
        children: [Text(l.nothingSelected, key: const Key('nothingSelected'))],
      );
    }
    final doc = s.document;
    Widget fields(int step) => ListenableBuilder(
      key: Key('step-$step'),
      listenable: part == null ? s : Listenable.merge([part, part!.editor]),
      builder: (context, _) =>
          !doc.exists(step) || (part?.editor.step == step)
          ? const SizedBox()
          : StepFields(
              session: s,
              step: step,
              state: part?.state.step(step),
              onEdit: part == null ? null : () => part!.editor.open(step, l.opEditFeature(s.nameOf(step))),
            ),
    );
    final type = doc.entityType(id);
    if (type != 'body') {
      return ListView(
        key: const Key('propertiesPanel'),
        padding: const EdgeInsets.all(16),
        children: [
          Text(stepLabel(l, type), style: Theme.of(context).textTheme.labelMedium),
          if (stepTypes.contains(type)) fields(id),
        ],
      );
    }
    final layer = doc.getRef(id, 'layer').id;
    final own = doc.getColour(id, 'colour');
    return ListView(
      key: const Key('propertiesPanel'),
      padding: const EdgeInsets.all(16),
      children: [
        Text(l.typeBody, style: Theme.of(context).textTheme.labelMedium),
        const SizedBox(height: 8),
        ValueField(
          key: Key('prop-name-$id'),
          label: l.propName,
          value: s.nameOf(id),
          onCommit: (v) => s.rename(l.opRename, id, v),
        ),
        const SizedBox(height: 8),
        DropdownButtonFormField<int>(
          key: Key('prop-layer-$id'),
          initialValue: s.layers.contains(layer) ? layer : null,
          decoration: InputDecoration(labelText: l.propLayer),
          items: [for (final ly in s.layers) DropdownMenuItem(value: ly, child: Text(s.nameOf(ly)))],
          onChanged: (ly) {
            if (ly != null && ly != layer) _guard(context, () => s.setLayer(l.opLayer, id, ly));
          },
        ),
        const SizedBox(height: 8),
        ListTile(
          key: Key('prop-colour-$id'),
          contentPadding: EdgeInsets.zero,
          title: Text(l.propColour),
          subtitle: Text(own.isByLayer ? l.byLayer : l.ownColour),
          trailing: CircleAvatar(radius: 14, backgroundColor: colourOf(s.displayColour(id))),
          onTap: () async {
            final c = await pickColour(context, current: own, allowByLayer: true);
            if (c != null && c != own && context.mounted) _guard(context, () => s.setColour(l.opColour, id, c));
          },
        ),
        for (final step in stepsOf(doc, id)) fields(step),
      ],
    );
  }
}

void _guard(BuildContext context, void Function() edit) {
  try {
    edit();
  } on Object catch (e) {
    showError(context, e);
  }
}

/// A text field that commits on Enter or when focus leaves, and shows why a commit failed.
class ValueField extends StatefulWidget {
  const ValueField({
    super.key,
    required this.label,
    required this.value,
    required this.onCommit,
    this.suffix,
    this.numeric = false,
    this.multiline = false,
    this.helper,
    this.clearOnCommit = false,
  });

  final String label;
  final String value;
  final String? suffix;
  final bool numeric;
  final bool multiline;

  /// Shown under the field (an expression's current value).
  final String? helper;

  /// An action rather than a value (a multiplier): the text goes back to [value] once applied.
  final bool clearOnCommit;

  /// Throws to reject the text; the message is shown under the field.
  final void Function(String text) onCommit;

  @override
  State<ValueField> createState() => ValueFieldState();
}

class ValueFieldState extends State<ValueField> {
  late final TextEditingController _text = TextEditingController(text: widget.value);
  final _focus = FocusNode();
  String? _error;

  @override
  void initState() {
    super.initState();
    _focus.addListener(() {
      if (!_focus.hasFocus) _commit();
    });
  }

  @override
  void didUpdateWidget(ValueField oldWidget) {
    super.didUpdateWidget(oldWidget);
    // Undo, redo or another panel changed the value: show it unless the user is typing.
    if (!_focus.hasFocus && widget.value != _text.text) {
      _text.text = widget.value;
      _error = null;
    }
  }

  @override
  void dispose() {
    _text.dispose();
    _focus.dispose();
    super.dispose();
  }

  void _commit() {
    if (!mounted) return;
    final text = _text.text.trim();
    if (text == widget.value) {
      if (_error != null) setState(() => _error = null);
      return;
    }
    try {
      widget.onCommit(text);
      if (widget.clearOnCommit) _text.text = widget.value;
      setState(() => _error = null);
    } on AiocadCoreException catch (e) {
      setState(() => _error = e.message);
    } on FormatException catch (e) {
      setState(() => _error = e.message);
    } on ExpressionError catch (e) {
      setState(() => _error = e.message);
    }
  }

  @override
  Widget build(BuildContext context) {
    return Padding(
      padding: const EdgeInsets.only(bottom: 8),
      child: TextField(
        controller: _text,
        focusNode: _focus,
        keyboardType: widget.numeric
            ? const TextInputType.numberWithOptions(decimal: true, signed: true)
            : TextInputType.text,
        textInputAction: widget.multiline ? TextInputAction.newline : TextInputAction.done,
        minLines: 1,
        maxLines: widget.multiline ? 6 : 1,
        decoration: InputDecoration(
          labelText: widget.label,
          suffixText: widget.suffix,
          errorText: _error,
          helperText: widget.helper,
          isDense: true,
        ),
        onSubmitted: (_) => _commit(),
      ),
    );
  }
}

/// The document's bodies. Tap to select.
class ObjectsPanel extends StatelessWidget {
  const ObjectsPanel({super.key, required this.session});

  final DocumentSession session;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session;
    final bodies = s.bodies;
    if (bodies.isEmpty) {
      return ListView(padding: const EdgeInsets.all(16), children: [Text(l.noObjects)]);
    }
    return ListView(
      key: const Key('objectsPanel'),
      children: [
        for (final id in bodies)
          ListTile(
            key: Key('object-$id'),
            selected: id == s.selected,
            leading: CircleAvatar(radius: 10, backgroundColor: colourOf(s.displayColour(id))),
            title: Text(s.nameOf(id)),
            subtitle: Text(_layerName(s, id)),
            onTap: () => s.selected = id,
            trailing: IconButton(
              tooltip: l.deleteWhat(s.nameOf(id)),
              icon: const Icon(Icons.delete_outline),
              onPressed: () => _guard(context, () => s.remove(l.opDelete(s.nameOf(id)), id)),
            ),
          ),
      ],
    );
  }

  static String _layerName(DocumentSession s, int body) {
    final layer = s.document.getRef(body, 'layer').id;
    return s.document.exists(layer) ? s.nameOf(layer) : '';
  }
}

/// Layers: add, rename, show/hide, colour, and which one new objects go on.
class LayersPanel extends StatelessWidget {
  const LayersPanel({super.key, required this.session});

  final DocumentSession session;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session;
    final current = s.currentLayer;
    return ListView(
      key: const Key('layersPanel'),
      children: [
        for (final id in s.layers)
          ListTile(
            key: Key('layer-$id'),
            leading: IconButton(
              key: Key('layer-visible-$id'),
              tooltip: s.document.getBool(id, 'visible') ? l.hideLayer : l.showLayer,
              icon: Icon(s.document.getBool(id, 'visible') ? Icons.visibility_outlined : Icons.visibility_off_outlined),
              onPressed: () {
                final visible = !s.document.getBool(id, 'visible');
                _guard(context, () => s.setLayerVisible(visible ? l.opShowLayer : l.opHideLayer, id, visible));
              },
            ),
            title: Text(s.nameOf(id)),
            subtitle: Text([if (id == current) l.currentLayer, s.document.getString(id, 'linetype')].join(' · ')),
            onTap: () => layerDialog(context, s, id),
            trailing: Row(
              mainAxisSize: MainAxisSize.min,
              children: [
                IconButton(
                  key: Key('layer-lock-$id'),
                  tooltip: s.document.getBool(id, 'locked') ? l.unlockLayer : l.lockLayer,
                  icon: Icon(s.document.getBool(id, 'locked') ? Icons.lock_outline : Icons.lock_open_outlined),
                  onPressed: () {
                    final locked = !s.document.getBool(id, 'locked');
                    _guard(
                      context,
                      () => s.edit(
                        locked ? l.opLockLayer : l.opUnlockLayer,
                        () => s.document.setBool(id, 'locked', locked),
                      ),
                    );
                    // Locked objects can't be edited: drop them from the selection.
                    if (locked) {
                      s.selection = [
                        for (final e in s.selection)
                          if (s.document.getRef(e, 'layer').id != id) e,
                      ];
                    }
                  },
                ),
                IconButton(
                  tooltip: l.layerColour,
                  icon: CircleAvatar(radius: 10, backgroundColor: colourOf(s.document.getColour(id, 'colour'))),
                  onPressed: () async {
                    final now = s.document.getColour(id, 'colour');
                    final c = await pickColour(context, current: now);
                    if (c != null && c != now && context.mounted) _guard(context, () => s.setColour(l.opColour, id, c));
                  },
                ),
                IconButton(
                  tooltip: l.makeCurrentLayer,
                  icon: Icon(id == current ? Icons.radio_button_checked : Icons.radio_button_unchecked),
                  onPressed: id == current
                      ? null
                      : () => _guard(context, () => s.setCurrentLayer(l.opCurrentLayer, id)),
                ),
              ],
            ),
          ),
        Padding(
          padding: const EdgeInsets.all(12),
          child: OutlinedButton.icon(
            key: const Key('addLayer'),
            icon: const Icon(Icons.add),
            label: Text(l.addLayer),
            onPressed: () => _guard(context, () => s.addLayer(l.opAddLayer, l.layerName(s.layers.length))),
          ),
        ),
      ],
    );
  }
}
