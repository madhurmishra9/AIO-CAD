// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../model/workspace.dart';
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
  });

  final DocumentSession session;
  final Workspace workspace;
  final bool drafting;
  final bool planning;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return DefaultTabController(
      key: ValueKey((drafting, planning)),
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
                if (drafting) DraftPropertiesPanel(session: session) else PropertiesPanel(session: session),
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

String _propLabel(AppLocalizations l, String prop) => switch (prop) {
  'width' => l.propWidth,
  'depth' => l.propDepth,
  'height' => l.propHeight,
  'x' => l.propX,
  'y' => l.propY,
  'z' => l.propZ,
  _ => prop,
};

/// The selected object's properties. Each committed field is one undoable edit.
class PropertiesPanel extends StatelessWidget {
  const PropertiesPanel({super.key, required this.session});

  final DocumentSession session;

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
    final units = s.units;
    final layer = doc.getRef(id, 'layer').id;
    final own = doc.getColour(id, 'colour');
    return ListView(
      key: const Key('propertiesPanel'),
      padding: const EdgeInsets.all(16),
      children: [
        Text(l.boxPrimitive, style: Theme.of(context).textTheme.labelMedium),
        const SizedBox(height: 8),
        ValueField(
          key: Key('prop-name-$id'),
          label: l.propName,
          value: s.nameOf(id),
          onCommit: (v) => s.rename(l.opRename, id, v),
        ),
        for (final prop in boxLengthProps)
          LengthField(
            key: Key('prop-$prop-$id'),
            label: _propLabel(l, prop),
            mm: doc.getNumber(id, prop),
            unit: units,
            onCommit: (mm) => s.setLength(l.opChange(_propLabel(l, prop)), id, prop, mm),
          ),
        const SizedBox(height: 8),
        DropdownButtonFormField<int>(
          key: Key('prop-layer-$id'),
          initialValue: s.layers.contains(layer) ? layer : null,
          decoration: InputDecoration(labelText: l.propLayer),
          items: [for (final ly in s.layers) DropdownMenuItem(value: ly, child: Text(s.nameOf(ly)))],
          onChanged: (ly) {
            if (ly != null && ly != layer) _guard(context, () => s.setBoxLayer(l.opLayer, id, ly));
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

/// A length typed in the document's units. Commits on Enter or when focus leaves; shows the
/// engine's message if it rejects the value (e.g. a width of 0).
class LengthField extends StatelessWidget {
  const LengthField({super.key, required this.label, required this.mm, required this.unit, required this.onCommit});

  final String label;
  final double mm;
  final String unit;
  final void Function(double mm) onCommit;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return ValueField(
      label: label,
      value: formatLength(mm, unit),
      suffix: unitSuffix(unit),
      numeric: true,
      onCommit: (text) {
        final v = parseLength(text, unit);
        if (v == null) throw FormatException(l.notALength(text));
        if (formatLength(v, unit) != formatLength(mm, unit)) onCommit(v);
      },
    );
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

/// The document's objects (boxes in M1). Tap to select.
class ObjectsPanel extends StatelessWidget {
  const ObjectsPanel({super.key, required this.session});

  final DocumentSession session;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session;
    final boxes = s.boxes;
    if (boxes.isEmpty) {
      return ListView(padding: const EdgeInsets.all(16), children: [Text(l.noObjects)]);
    }
    return ListView(
      key: const Key('objectsPanel'),
      children: [
        for (final id in boxes)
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

  static String _layerName(DocumentSession s, int box) {
    final layer = s.document.getRef(box, 'layer').id;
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
