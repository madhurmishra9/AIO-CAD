// SPDX-License-Identifier: GPL-3.0-or-later
// Draft-mode panels: properties of the selected drawing entities (every number an expression
// field), the drawing's objects by type, layers with lock, line type and weight, and variables.
import 'dart:math' as math;

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../draft/constraint_ui.dart';
import '../draft/dim_tools.dart';
import '../draft/tools.dart' show DraftToolKind, linkedPath;
import '../model/session.dart';
import '../part/part_controller.dart';
import '../part/step_fields.dart';
import '../plan/plan_panels.dart';
import '../plan/site.dart';
import '../plan/building_tools.dart';
import '../plan/plan_tools.dart' show openingKindLabel;
import '../sheet/sheet_dims.dart' show measuresPart;
import '../sheet/sheet_panels.dart';
import '../sheet/table_editor.dart';
import '../model/units.dart';
import 'dialogs.dart';
import 'dim_style_ui.dart';
import 'font_field.dart';
import 'panels.dart';

/// Line types the renderer draws (core/src/draw2d/linetypes.cpp).
const lineTypes = ['continuous', 'dashed', 'hidden', 'center', 'phantom', 'dotted', 'dashdot'];

/// DXF line weights, in 1/100 mm.
const lineWeights = [
  0,
  5,
  9,
  13,
  15,
  18,
  20,
  25,
  30,
  35,
  40,
  50,
  53,
  60,
  70,
  80,
  90,
  100,
  106,
  120,
  140,
  158,
  200,
  211,
];

String typeLabel(AppLocalizations l, String type) => switch (type) {
  'line' => l.toolLine,
  'polyline' => l.toolPolyline,
  'circle' => l.toolCircle,
  'arc' => l.toolArc,
  'point' => l.toolPoint,
  'text' => l.toolText,
  'ellipse' => l.typeEllipse,
  'spline' => l.typeSpline,
  'dimension' => l.typeDimension,
  'constraint' => l.typeConstraint,
  'insert' => l.typeInsert,
  'hatch' => l.toolHatch,
  'wall' => l.typeWall,
  'opening' => l.typeOpening,
  'column' => l.typeColumn,
  'stair' => l.typeStair,
  'beam' => l.typeBeam,
  'slab' => l.typeSlab,
  'roof' => l.typeRoof,
  'image' => l.typeImage,
  'room' => l.typeRoom,
  'plot' => l.typePlot,
  'north_arrow' => l.typeNorthArrow,
  'sheet' => l.typeSheet,
  'view' => l.typeView,
  'leader' => l.typeLeader,
  'centre_mark' => l.typeCentreMark,
  'table' => l.typeTable,
  _ => type,
};

void _guard(BuildContext context, void Function() edit) {
  try {
    edit();
  } on Object catch (e) {
    showError(context, e);
  }
}

/// A number property as an expression field. A plain value is stored as the value; anything
/// else (a formula, a variable) binds the property to the expression, which the engine keeps
/// up to date. The bound value shows under the field.
class NumberPropField extends StatelessWidget {
  const NumberPropField({
    super.key,
    required this.session,
    required this.id,
    required this.prop,
    required this.label,
    this.expect = ExprExpect.length,
    this.change,
  });

  final DocumentSession session;
  final int id;
  final String prop;
  final String label;
  final ExprExpect expect;

  /// Makes the change, instead of an undo step of its own.
  final void Function(void Function() set)? change;

  String _format(double v) => switch (expect) {
    ExprExpect.length => formatLength(v, session.units),
    _ => formatNumber(v),
  };

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final doc = session.document;
    final expr = doc.getExpression(id, prop);
    final value = doc.getNumber(id, prop);
    return ValueField(
      key: Key('prop-$prop-$id'),
      label: label,
      value: expr.isNotEmpty ? expr : _format(value),
      suffix: switch (expect) {
        ExprExpect.length => unitSuffix(session.units),
        ExprExpect.angle => '°',
        _ => null,
      },
      helper: expr.isNotEmpty ? l.expressionValue(_format(value)) : null,
      onCommit: (text) {
        if (change case final change?) return change(() => session.numberSetter(id, prop, text, expect)());
        session.edit(l.opChange(label), session.numberSetter(id, prop, text, expect));
      },
    );
  }
}

/// A point property as two expression fields (evaluated once; points don't bind).
class PointPropField extends StatelessWidget {
  const PointPropField({super.key, required this.session, required this.id, required this.prop, required this.label});

  final DocumentSession session;
  final int id;
  final String prop;
  final String label;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final doc = session.document;
    final p = doc.getPoint(id, prop);
    double eval(String text) {
      final plain = parseLength(text, session.units);
      return plain ?? AiocadCore.instance!.evaluate(text, document: doc, expect: ExprExpect.length).value;
    }

    Widget axis(String name, double v, Point2 Function(double) make) => Expanded(
      child: ValueField(
        key: Key('prop-$prop-$name-$id'),
        label: l.coordinateLabel(label, name),
        value: formatLength(v, session.units),
        numeric: true,
        onCommit: (text) {
          final nv = eval(text);
          session.edit(l.opChange(label), () => doc.setPoint(id, prop, make(nv)));
        },
      ),
    );

    return Row(
      crossAxisAlignment: CrossAxisAlignment.start,
      children: [
        axis('X', p.x, (x) => Point2(x, doc.getPoint(id, prop).y)),
        const SizedBox(width: 8),
        axis('Y', p.y, (y) => Point2(doc.getPoint(id, prop).x, y)),
      ],
    );
  }
}

/// The selected drawing entities: geometry of one, and the style of all.
class DraftPropertiesPanel extends StatelessWidget {
  const DraftPropertiesPanel({super.key, required this.session, this.part, this.onTool});

  final DocumentSession session;
  final PartController? part;

  /// Starts a tool for the selection.
  final ValueChanged<DraftToolKind>? onTool;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session;
    final sel = s.selection;
    if (sel.isEmpty && s.sheet != 0) return SheetProperties(session: s);
    if (sel.isEmpty) {
      return ListView(
        padding: const EdgeInsets.all(16),
        children: [
          Text(l.draftNothingSelected, key: const Key('nothingSelected')),
          if (s.sketch case final sketch when sketch != 0)
            ListenableBuilder(
              listenable: part ?? s,
              builder: (context, _) => s.sketch != sketch
                  ? const SizedBox()
                  : StepFields(session: s, step: sketch, state: part?.state.step(sketch)),
            ),
        ],
      );
    }
    final doc = s.document;
    final theme = Theme.of(context);
    final children = <Widget>[];
    if (sel.any((id) => isRule(doc.entityType(id)))) {
      // They have no geometry or style of their own.
      return ListView(
        key: const Key('propertiesPanel'),
        padding: const EdgeInsets.all(16),
        children: [
          for (final id in sel)
            Text(
              isRule(doc.entityType(id))
                  ? describeRule(l, doc, id, (t) => typeLabel(l, t))
                  : l.ruleObject(typeLabel(l, doc.entityType(id)), id),
            ),
        ],
      );
    }
    if (sel.length == 1) {
      final id = sel.single;
      final type = doc.entityType(id);
      children.add(Text(typeLabel(l, type), style: theme.textTheme.labelMedium));
      children.add(const SizedBox(height: 8));
      children.addAll(_geometry(context, l, id, type));
    } else {
      children.add(Text(l.objectsSelected(sel.length), style: theme.textTheme.labelMedium));
      children.add(const SizedBox(height: 8));
      if (sel.every((id) => doc.entityType(id) == 'dimension')) children.add(DimStyleField(session: s, ids: sel));
      if (sel.every((id) => const ['text', 'field', 'leader', 'table'].contains(doc.entityType(id)))) {
        children.add(FontField(session: s, ids: sel));
      }
    }
    children.addAll(_group(context, l));
    children.addAll(sel.any((id) => doc.entityType(id) == 'view') ? _layerOf(context, l, sel) : _style(context, l, sel));
    return ListView(key: const Key('propertiesPanel'), padding: const EdgeInsets.all(16), children: children);
  }

  /// What puts the selection in a group or takes it out of one.
  List<Widget> _group(BuildContext context, AppLocalizations l) {
    final s = session;
    final groups = s.groupsOf(s.selection);
    if (groups.isEmpty && s.selection.length < 2) return const [];
    final one = groups.length == 1 ? groups.single : null;
    return [
      if (one != null)
        ValueField(
          key: Key('groupName-$one'),
          label: l.groupName,
          value: s.document.entityName(one),
          onCommit: (t) => s.rename(l.opChange(l.groupName), one, t.trim()),
        ),
      Wrap(
        spacing: 8,
        children: [
          if (s.canGroup)
            OutlinedButton.icon(
              key: const Key('group'),
              icon: const Icon(Icons.group_work_outlined),
              onPressed: () => _guard(context, () => s.group(l.opGroup)),
              label: Text(l.group),
            ),
          if (groups.isNotEmpty)
            OutlinedButton.icon(
              key: const Key('ungroup'),
              icon: const Icon(Icons.workspaces_outlined),
              onPressed: () => _guard(context, () => s.ungroup(l.opUngroup)),
              label: Text(l.ungroup),
            ),
        ],
      ),
      if (groups.isNotEmpty)
        SwitchListTile(
          key: const Key('wholeGroups'),
          contentPadding: EdgeInsets.zero,
          title: Text(l.wholeGroups),
          subtitle: Text(l.wholeGroupsHint),
          value: s.wholeGroups,
          onChanged: (v) => s.wholeGroups = v,
        ),
      const SizedBox(height: 8),
    ];
  }

  /// Null on a hidden layer: it isn't worked out then.
  static RoofInfo? _roof(AiocadDocument doc, int id) {
    try {
      return doc.roofInfo(id);
    } on AiocadCoreException {
      return null;
    }
  }

  List<Widget> _geometry(BuildContext context, AppLocalizations l, int id, String type) {
    final s = session;
    final doc = s.document;
    NumberPropField num(String prop, String label, [ExprExpect e = ExprExpect.length]) =>
        NumberPropField(session: s, id: id, prop: prop, label: label, expect: e);
    PointPropField pt(String prop, String label) => PointPropField(session: s, id: id, prop: prop, label: label);
    // A whole number, such as how many steps.
    Widget whole(String prop, String label) => ValueField(
      key: Key('prop-$prop-$id'),
      label: label,
      value: '${doc.getInt(id, prop)}',
      numeric: true,
      onCommit: (t) => s.edit(
        l.opChange(label),
        () => doc.setInt(id, prop, int.tryParse(t) ?? (throw FormatException(l.notWhole))),
      ),
    );
    Widget info(String text) => Padding(
      padding: const EdgeInsets.only(bottom: 8),
      child: Text(text, style: Theme.of(context).textTheme.bodySmall),
    );
    Widget toggle(String prop, String label) => SwitchListTile(
      key: Key('prop-$prop-$id'),
      contentPadding: EdgeInsets.zero,
      title: Text(label),
      value: doc.getBool(id, prop),
      onChanged: (v) => _guard(context, () => s.edit(l.opChange(label), () => doc.setBool(id, prop, v))),
    );
    Widget choice(String prop, String label, List<String> values, [Map<String, String> names = const {}]) => Padding(
      padding: const EdgeInsets.only(bottom: 8),
      child: DropdownButtonFormField<String>(
        key: Key('prop-$prop-$id'),
        initialValue: doc.getString(id, prop),
        isExpanded: true,
        decoration: InputDecoration(labelText: label, isDense: true),
        items: [
          for (final v in values)
            DropdownMenuItem(
              value: v,
              child: Text(names[v] ?? v, overflow: TextOverflow.ellipsis),
            ),
        ],
        onChanged: (v) {
          if (v != null) _guard(context, () => s.edit(l.opChange(label), () => doc.setString(id, prop, v)));
        },
      ),
    );

    switch (type) {
      case 'point':
        return [pt('position', l.propPosition)];
      case 'line':
        final a = doc.getPoint(id, 'start'), b = doc.getPoint(id, 'end');
        final len = math.sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
        final ang = math.atan2(b.y - a.y, b.x - a.x) * 180 / math.pi;
        return [
          pt('start', l.propStart),
          pt('end', l.propEnd),
          info(
            '${l.propLength}: ${formatLength(len, s.units)} ${unitSuffix(s.units)}   ${l.propAngle}: ${formatNumber(ang, 3)}°',
          ),
        ];
      case 'circle':
        return [pt('centre', l.propCentre), num('radius', l.propRadius)];
      case 'arc':
        return [
          pt('centre', l.propCentre),
          num('radius', l.propRadius),
          num('start_angle', l.propStartAngle, ExprExpect.angle),
          num('end_angle', l.propEndAngle, ExprExpect.angle),
        ];
      case 'ellipse':
        return [pt('centre', l.propCentre), pt('major', l.propMajor), num('ratio', l.propRatio, ExprExpect.number)];
      case 'polyline':
        return [
          info(l.propVertices(doc.getPoints(id, 'vertices').length)),
          toggle('closed', l.propClosed),
          num('width', l.propPolylineWidth),
        ];
      case 'text':
        return [
          ValueField(
            key: Key('prop-text-$id'),
            label: l.propText,
            value: doc.getString(id, 'text'),
            multiline: doc.getBool(id, 'multiline'),
            onCommit: (t) => s.edit(l.opChange(l.propText), () => doc.setString(id, 'text', t)),
          ),
          pt('position', l.propPosition),
          num('height', l.propTextHeight),
          FontField(session: s, ids: [id]),
          num('rotation', l.propRotation, ExprExpect.angle),
          choice('halign', l.propHAlign, const ['left', 'center', 'right']),
          choice('valign', l.propVAlign, const ['baseline', 'bottom', 'middle', 'top']),
        ];
      case 'insert':
        final block = doc.getRef(id, 'block').id;
        final file = linkedPath(doc, block);
        return [
          info(file == null ? s.nameOf(block) : l.linkShows(file)),
          if (file != null)
            Wrap(
              spacing: 8,
              children: [
                if (onTool case final start?) ...[
                  TextButton(
                    key: Key('linkUpdate-$id'),
                    onPressed: () => start(DraftToolKind.linkUpdate),
                    child: Text(l.linkUpdate),
                  ),
                  TextButton(
                    key: Key('linkReplace-$id'),
                    onPressed: () => start(DraftToolKind.linkReplace),
                    child: Text(l.linkReplace),
                  ),
                ],
                TextButton(
                  key: Key('linkOwn-$id'),
                  onPressed: () => _guard(context, () => s.edit(l.linkOwn, () => doc.unlink(block))),
                  child: Text(l.linkOwn),
                ),
              ],
            ),
          pt('position', l.propPosition),
          num('scale_x', l.propScaleX, ExprExpect.number),
          num('scale_y', l.propScaleY, ExprExpect.number),
          num('rotation', l.propRotation, ExprExpect.angle),
          ...blockFieldEditors(context, s, id),
        ];
      case 'view':
        return [
          ListenableBuilder(
            listenable: part ?? s,
            builder: (context, _) => switch (part?.state.viewProblems[id]) {
              final problem? => Text(
                problem,
                key: Key('viewProblem-$id'),
                style: TextStyle(color: Theme.of(context).colorScheme.error),
              ),
              null => const SizedBox(),
            },
          ),
          ...viewProperties(context, s, id),
        ];
      case 'dimension':
        final measured = doc.dimensionText(id);
        final driving = doc.getBool(id, 'driving');
        return [
          if (!driving) info('${l.propMeasured}: ${measured.text}'),
          if (s.sheet != 0 && measuresPart(doc, id))
            ListenableBuilder(
              listenable: part ?? s,
              builder: (context, _) {
                if (!doc.exists(id)) return const SizedBox();
                final lost = doc.getBool(id, 'lost') || (part?.state.lost.contains(id) ?? false);
                return Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    if (lost)
                      Text(
                        l.dimLost,
                        key: Key('dimLost-$id'),
                        style: TextStyle(color: Theme.of(context).colorScheme.error),
                      ),
                    if (onTool case final start?)
                      TextButton(
                        key: Key('dimAgain-$id'),
                        onPressed: () => start(DraftToolKind.dimAgain),
                        child: Text(l.dimAgain),
                      ),
                  ],
                );
              },
            ),
          if (canDrive(doc, id))
            SwitchListTile(
              key: Key('prop-driving-$id'),
              contentPadding: EdgeInsets.zero,
              title: Text(l.propDriving),
              subtitle: Text(l.propDrivingHint),
              value: driving,
              onChanged: (v) =>
                  _guard(context, () => s.edit(l.opDimSize, strict: true, () => setDriving(doc, id, v))),
            ),
          DimStyleField(session: s, ids: [id]),
          if (driving)
            doc.getString(id, 'kind') == 'angular'
                ? num('angle', l.propAngle, ExprExpect.angle)
                : num('length', l.propDimSize),
          ValueField(
            key: Key('prop-text-$id'),
            label: l.propDimText,
            value: doc.getString(id, 'text'),
            onCommit: (t) => s.edit(l.opChange(l.propDimText), () => doc.setString(id, 'text', t)),
          ),
        ];
      case 'leader':
        final ofHole = doc.getString(id, 'note') == 'hole';
        return [
          if (ofHole) Padding(padding: const EdgeInsets.only(bottom: 8), child: Text(l.holeNoteSays)),
          ValueField(
            key: Key('prop-text-$id'),
            label: ofHole ? l.propHoleNoteMore : l.propText,
            value: doc.getString(id, 'text'),
            multiline: true,
            onCommit: (t) => s.edit(l.opChange(l.propText), () => doc.setString(id, 'text', t)),
          ),
          num('height', l.propTextHeight),
          FontField(session: s, ids: [id]),
          choice('tip', l.leaderTip, const ['arrow', 'dot', 'none'], {
            'arrow': l.leaderTipArrow,
            'dot': l.leaderTipDot,
            'none': l.leaderTipNone,
          }),
        ];
      case 'table':
        final source = doc.getString(id, 'source');
        return [
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: DropdownButtonFormField<String>(
              key: Key('prop-source-$id'),
              initialValue: source == 'assembly' ? '${doc.getRef(id, 'of').id}' : source,
              isExpanded: true,
              decoration: InputDecoration(labelText: l.tableSource, isDense: true),
              items: [
                for (final (v, name) in [
                  ('', l.optionTableEmpty),
                  ('rooms', l.optionTableRooms),
                  ('bodies', l.optionTableBodies),
                  for (final a in s.assemblies) ('$a', l.tableOfAssembly(s.nameOf(a))),
                ])
                  DropdownMenuItem(value: v, child: Text(name, overflow: TextOverflow.ellipsis)),
              ],
              onChanged: (v) {
                if (v == null) return;
                final of = int.tryParse(v) ?? 0;
                _guard(context, () => s.edit(l.opChange(l.tableSource), () {
                  doc
                    ..setString(id, 'source', of != 0 ? 'assembly' : v)
                    ..setRef(id, 'of', EntityRef(of));
                }));
              },
            ),
          ),
          pt('position', l.propPosition),
          num('height', l.propTextHeight),
          FontField(session: s, ids: [id]),
          toggle('header', l.tableHeader),
          if (source.isEmpty)
            OutlinedButton.icon(
              key: Key('editTable-$id'),
              onPressed: () => editTable(context, s, id),
              icon: const Icon(Icons.table_chart_outlined),
              label: Text(l.tableEdit),
            ),
        ];
      case 'field':
        ValueField said(String prop, String label) => ValueField(
          key: Key('prop-$prop-$id'),
          label: label,
          value: doc.getString(id, prop),
          onCommit: (t) => s.edit(l.opChange(label), () => doc.setString(id, prop, t)),
        );
        return [
          said('tag', l.propName),
          said('prompt', l.fieldPrompt),
          said('text', l.fieldDefault),
          info(l.fieldHint('{sheet}, {number}, {count}, {scale}, {paper}, {document}')),
          pt('position', l.propPosition),
          num('height', l.propTextHeight),
          FontField(session: s, ids: [id]),
          num('width', l.fieldWidth),
          num('rotation', l.propRotation, ExprExpect.angle),
          choice('halign', l.propHAlign, const ['left', 'center', 'right']),
          choice('valign', l.propVAlign, const ['baseline', 'bottom', 'middle', 'top']),
        ];
      case 'hatch':
        return _hatch(context, l, id, info, num);
      case 'wall':
        final a = doc.getPoint(id, 'start'), b = doc.getPoint(id, 'end');
        final len = math.sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
        return [
          pt('start', l.propStart),
          pt('end', l.propEnd),
          info('${l.propLength}: ${formatLength(len, s.units)} ${unitSuffix(s.units)}'),
          num('thickness', l.propThickness),
          num('height', l.propHeightToSlab),
          choice(
            'justification',
            l.propJustification,
            const ['centre', 'left', 'right'],
            {'centre': l.justifyCentre, 'left': l.justifyLeft, 'right': l.justifyRight},
          ),
        ];
      case 'opening':
        final kinds = const [
          'door',
          'double_door',
          'sliding_door',
          'opening',
          'window',
          'sliding_window',
          'fixed_window',
          'ventilator',
        ];
        final wall = doc.getRef(id, 'wall').id;
        return [
          if (doc.exists(wall)) info('${l.propWall}: ${s.nameOf(wall)}'),
          choice('kind', l.propKind, kinds, {for (final k in kinds) k: openingKindLabel(l, k)}),
          num('offset', l.propOffset),
          num('width', l.propWidth),
          num('height', l.propHeight),
          num('sill', l.propSill),
          choice('hinge', l.propHinge, const ['start', 'end'], {'start': l.valueStart, 'end': l.valueEnd}),
          choice('side', l.propSide, const ['left', 'right'], {'left': l.valueLeft, 'right': l.valueRight}),
          num('frame', l.propFrame),
        ];
      case 'column':
        return [
          pt('centre', l.propCentre),
          choice(
            'shape',
            l.propShape,
            const ['rectangle', 'round'],
            {'rectangle': l.shapeRectangle, 'round': l.shapeRound},
          ),
          num('width', l.propWidth),
          num('depth', l.propDepth),
          num('rotation', l.propRotation, ExprExpect.angle),
          num('height', l.propHeightToSlab),
        ];
      case 'image':
        final size = doc.pictureSize(doc.getString(id, 'media'));
        // Its proportions stay: one side follows the other.
        ValueField side(String prop, String label, String other) => ValueField(
          key: Key('prop-$prop-$id'),
          label: label,
          value: formatLength(doc.getNumber(id, prop), s.units),
          numeric: true,
          onCommit: (text) {
            final v =
                parseLength(text, s.units) ??
                AiocadCore.instance!.evaluate(text, document: doc, expect: ExprExpect.length).value;
            s.edit(l.opChange(label), () {
              final k = v / doc.getNumber(id, prop);
              doc.setNumber(id, prop, v);
              doc.setNumber(id, other, doc.getNumber(id, other) * k);
            });
          },
        );
        return [
          if (size == null)
            Padding(
              padding: const EdgeInsets.only(bottom: 8),
              child: Text(
                l.pictureMissing,
                key: Key('pictureMissing-$id'),
                style: TextStyle(color: Theme.of(context).colorScheme.error),
              ),
            )
          else
            info(l.pictureSize(size.width, size.height)),
          if (onTool case final start?)
            Wrap(
              spacing: 8,
              children: [
                if (size != null)
                  TextButton(
                    key: Key('pictureScale-$id'),
                    onPressed: () => start(DraftToolKind.pictureScale),
                    child: Text(l.toolPictureScale),
                  ),
                TextButton(
                  key: Key('pictureReplace-$id'),
                  onPressed: () => start(DraftToolKind.pictureReplace),
                  child: Text(l.pictureReplace),
                ),
              ],
            ),
          pt('position', l.propPosition),
          side('width', l.propWidth, 'height'),
          side('height', l.propHeight, 'width'),
          num('rotation', l.propRotation, ExprExpect.angle),
          ValueField(
            key: Key('prop-opacity-$id'),
            label: l.propOpacity,
            value: (doc.getNumber(id, 'opacity') * 100).round().toString(),
            numeric: true,
            onCommit: (text) {
              final v = double.tryParse(text.replaceAll('%', '').trim());
              if (v == null || v < 0 || v > 100) throw FormatException(l.opacityRange);
              s.edit(l.opChange(l.propOpacity), () => doc.setNumber(id, 'opacity', v / 100));
            },
          ),
        ];
      case 'stair':
        final kind = doc.getString(id, 'kind');
        final worked = doc.stairInfo(floor: doc.getRef(id, 'owner').id, id: id);
        return [
          Text(
            stairText(l, worked, doc.getNumber(id, 'going'), s.units),
            key: Key('stairInfo-$id'),
            style: Theme.of(context).textTheme.bodySmall?.copyWith(
              color: worked.warning.isEmpty ? null : Theme.of(context).colorScheme.error,
            ),
          ),
          const SizedBox(height: 8),
          choice('kind', l.propKind, stairKinds, {for (final k in stairKinds) k: stairKindLabel(l, k)}),
          if (kind != 'straight')
            choice('turn', l.propTurn, const ['left', 'right'], {'left': l.stairLeft, 'right': l.stairRight}),
          pt('position', l.propPosition),
          num('rotation', l.propRotation, ExprExpect.angle),
          num('width', l.propWidth),
          num('going', l.propGoing),
          whole('steps', l.propSteps),
          if (kind != 'straight') whole('first', l.propFirst),
          if (kind == 'u') num('gap', l.propGap),
          num('height', l.propStairHeight),
        ];
      case 'beam':
        return [
          pt('start', l.propStart),
          pt('end', l.propEnd),
          num('width', l.propWidth),
          num('depth', l.propDepth),
          num('drop', l.propDrop),
        ];
      case 'slab':
        return [
          info(l.propVertices(doc.getPoints(id, 'vertices').length)),
          toggle('opening', l.slabOpening),
          if (!doc.getBool(id, 'opening')) ...[num('thickness', l.propThickness), num('top', l.propSlabTop)],
        ];
      case 'roof':
        final kind = doc.getString(id, 'kind');
        final own = doc.getPoints(id, 'vertices').isNotEmpty;
        final RoofInfo? worked = _roof(doc, id);
        return [
          if (worked != null && worked.problem.isNotEmpty)
            Padding(
              padding: const EdgeInsets.only(bottom: 8),
              child: Text(
                worked.problem,
                key: Key('roofProblem-$id'),
                style: TextStyle(color: Theme.of(context).colorScheme.error),
              ),
            )
          else if (worked != null)
            info(l.roofTop('${formatLength(worked.top, s.units)} ${unitSuffix(s.units)}'.trim())),
          choice('kind', l.propKind, roofKinds, {for (final k in roofKinds) k: roofKindLabel(l, k)}),
          if (kind != 'flat') num('pitch', l.propPitch, ExprExpect.angle),
          if (kind == 'shed') num('fall', l.propFall, ExprExpect.angle),
          if (onTool case final start? when kind == 'gable' || kind == 'hip')
            Align(
              alignment: AlignmentDirectional.centerStart,
              child: TextButton(
                key: Key('gables-$id'),
                onPressed: () => start(DraftToolKind.gable),
                child: Text(l.gableChoose),
              ),
            ),
          num('overhang', l.propOverhang),
          num('thickness', l.propThickness),
          num('base', l.propRoofBase),
          info(own ? l.roofOutlineOwn : l.roofOutlineWalls),
          if (own)
            Align(
              alignment: AlignmentDirectional.centerStart,
              child: TextButton(
                key: Key('roofWalls-$id'),
                onPressed: () => _guard(
                  context,
                  () => s.edit(l.roofFollowWalls, () {
                    doc.setPoints(id, 'vertices', const []);
                    doc.setNumbers(id, 'gables', const []);
                  }),
                ),
                child: Text(l.roofFollowWalls),
              ),
            ),
        ];
      case 'room':
        return [
          ValueField(
            key: Key('prop-name-$id'),
            label: l.propName,
            value: doc.entityName(id),
            onCommit: (t) {
              if (t.trim().isNotEmpty) s.rename(l.opRenameRoom, id, t.trim());
            },
          ),
          pt('label', l.propLabel),
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Expanded(
                child: ValueField(
                  key: Key('prop-finish-$id'),
                  label: l.propFinish,
                  value: doc.getString(id, 'finish'),
                  onCommit: (t) => s.edit(l.opChange(l.propFinish), () => doc.setString(id, 'finish', t)),
                ),
              ),
              PopupMenuButton<String>(
                key: Key('finishes-$id'),
                tooltip: l.finishChoose,
                icon: const Icon(Icons.arrow_drop_down),
                onSelected: (t) {
                  if (t == doc.getString(id, 'finish')) return;
                  _guard(context, () => s.edit(l.opChange(l.propFinish), () => doc.setString(id, 'finish', t)));
                },
                itemBuilder: (_) => [for (final f in floorFinishes) PopupMenuItem(value: f, child: Text(f))],
              ),
            ],
          ),
        ];
      case 'plot':
        final v = plotVertices(doc, id);
        final north = doc.getNumber(AC_ENTITY_DOCUMENT, 'north_angle');
        final sb = doc.getNumbers(id, 'setbacks');
        return [
          info(l.propVertices(v.length)),
          Padding(
            padding: const EdgeInsets.only(bottom: 8),
            child: DropdownButtonFormField<String>(
              key: Key('prop-facing-$id'),
              initialValue: facingOf(v, north),
              isExpanded: true,
              decoration: InputDecoration(labelText: l.propFacing, isDense: true),
              items: [for (final c in compass.keys) DropdownMenuItem(value: c, child: Text(compassLabel(l, c)))],
              onChanged: (c) {
                if (c == null) return;
                _guard(
                  context,
                  () => s.edit(
                    l.opChange(l.propFacing),
                    () => doc.setNumber(AC_ENTITY_DOCUMENT, 'north_angle', northFor(v, c)),
                  ),
                );
              },
            ),
          ),
          for (var i = 0; i < v.length; i++)
            ValueField(
              key: Key('prop-setback-$i-$id'),
              label: l.propSetback(plotEdgeLabel(l, i, v.length)),
              value: formatLength(sb.length == v.length ? sb[i] : 0, s.units),
              numeric: true,
              onCommit: (text) {
                final x =
                    parseLength(text, s.units) ??
                    AiocadCore.instance!.evaluate(text, document: doc, expect: ExprExpect.length).value;
                final next = sb.length == v.length ? List.of(sb) : List<double>.filled(v.length, 0);
                next[i] = x;
                s.edit(l.toolSetbacks, () => doc.setNumbers(id, 'setbacks', next));
              },
            ),
        ];
      case 'north_arrow':
        return [
          pt('position', l.propPosition),
          num('size', l.propSize),
          NumberPropField(
            session: s,
            id: AC_ENTITY_DOCUMENT,
            prop: 'north_angle',
            label: l.propNorthAngle,
            expect: ExprExpect.angle,
          ),
        ];
      default:
        return const [];
    }
  }

  /// Pattern (or solid), scale and angle. A hatch from a drawing file keeps that file's pattern
  /// lines: a scale or angle change scales or turns them, a new pattern replaces them.
  List<Widget> _hatch(
    BuildContext context,
    AppLocalizations l,
    int id,
    Widget Function(String) info,
    NumberPropField Function(String, String, [ExprExpect]) num,
  ) {
    final s = session;
    final doc = s.document;
    final pattern = doc.getString(id, 'pattern');
    final names = [for (final p in AiocadCore.instance!.hatchPatterns()) p.name];
    final lines = doc.getNumbers(id, 'pattern_lines');
    Widget placed(String prop, String label, {required bool angle}) {
      if (lines.isEmpty) return num(prop, label, angle ? ExprExpect.angle : ExprExpect.number);
      return ValueField(
        key: Key('prop-$prop-$id'),
        label: label,
        value: formatNumber(doc.getNumber(id, prop)),
        suffix: angle ? '°' : null,
        onCommit: (text) {
          final v = double.tryParse(text.replaceAll('°', '').trim());
          if (v == null || (!angle && !(v > 0))) throw FormatException(l.hatchScalePositive);
          final old = doc.getNumber(id, prop);
          s.edit(l.opChange(label), () {
            final k = angle ? 1.0 : (old > 0 ? v / old : v);
            doc.setNumbers(id, 'pattern_lines', placePatternLines(lines, k, angle ? v - old : 0));
            doc.setNumber(id, prop, v);
          });
        },
      );
    }

    return [
      info(l.propHatchLoops(doc.getNumbers(id, 'loops').length)),
      ...switch (doc.hatchState(id)) {
        HatchState.free => const <Widget>[],
        final state => [
          info(
            state == HatchState.open
                ? l.hatchOpen
                : l.hatchFollows(doc.getAnchors(id, 'anchors').length),
          ),
          Align(
            alignment: AlignmentDirectional.centerStart,
            child: TextButton(
              key: Key('hatchDetach-$id'),
              onPressed: () => s.edit(l.hatchDetach, () => doc.setAnchors(id, 'anchors', const [])),
              child: Text(l.hatchDetach),
            ),
          ),
        ],
      },
      Padding(
        padding: const EdgeInsets.only(bottom: 8),
        child: DropdownButtonFormField<String>(
          key: Key('prop-pattern-$id'),
          initialValue: pattern,
          decoration: InputDecoration(labelText: l.hatchPattern, isDense: true),
          items: [
            DropdownMenuItem(value: 'SOLID', child: Text(l.hatchSolidOption)),
            for (final n in [if (pattern != 'SOLID' && !names.contains(pattern)) pattern, ...names])
              DropdownMenuItem(value: n, child: Text(n)),
          ],
          onChanged: (v) {
            if (v == null || v == pattern) return;
            final suggested = [
              for (final p in AiocadCore.instance!.hatchPatterns())
                if (p.name == v) p.suggestedScale,
            ];
            _guard(
              context,
              () => s.edit(l.opChange(l.hatchPattern), () {
                doc.setString(id, 'pattern', v);
                doc.setNumbers(id, 'pattern_lines', const []);
                if (suggested.isNotEmpty) doc.setNumber(id, 'scale', suggested.first);
              }),
            );
          },
        ),
      ),
      if (pattern != 'SOLID') ...[
        if (lines.isNotEmpty) info(l.propHatchForeign),
        placed('scale', l.hatchScale, angle: false),
        placed('angle', l.hatchAngle, angle: true),
      ],
    ];
  }

  List<Widget> _layerOf(BuildContext context, AppLocalizations l, List<int> ids) {
    final s = session, doc = s.document;
    final layer = doc.getRef(ids.first, 'layer').id;
    final same = ids.every((id) => doc.getRef(id, 'layer').id == layer) && s.layers.contains(layer);
    return [
      const SizedBox(height: 8),
      DropdownButtonFormField<int>(
        key: const Key('prop-layer'),
        initialValue: same ? layer : null,
        decoration: InputDecoration(labelText: l.propLayer, isDense: true),
        items: [for (final ly in s.layers) DropdownMenuItem(value: ly, child: Text(s.nameOf(ly)))],
        onChanged: (ly) {
          if (ly == null) return;
          _guard(
            context,
            () => s.edit(l.opLayer, () {
              for (final id in ids) {
                doc.setRef(id, 'layer', EntityRef(ly));
              }
            }),
          );
        },
      ),
    ];
  }

  /// Layer, colour, line type, line weight and construction, for one or many entities.
  List<Widget> _style(BuildContext context, AppLocalizations l, List<int> ids) {
    final s = session;
    final doc = s.document;
    T? common<T>(T Function(int) get) {
      final first = get(ids.first);
      return ids.every((id) => get(id) == first) ? first : null;
    }

    void setAll(String label, void Function(int id) set) =>
        _guard(context, () => s.edit(label, () => ids.forEach(set)));
    final colour = common((id) => doc.getColour(id, 'colour'));
    // Plan objects have a layer and a colour only: their lines come from the plan's style.
    final drawing = ids.every((id) => !planTypes.contains(doc.entityType(id)));
    final lt = drawing ? common((id) => doc.getString(id, 'linetype')) : null;
    final lw = drawing ? common((id) => doc.getInt(id, 'lineweight')) : null;
    final construction = drawing ? common((id) => doc.getBool(id, 'construction')) : null;
    return [
      ..._layerOf(context, l, ids),
      ListTile(
        key: const Key('prop-colour'),
        contentPadding: EdgeInsets.zero,
        title: Text(l.propColour),
        subtitle: Text(colour == null ? '—' : (colour.isByLayer ? l.byLayer : l.ownColour)),
        trailing: colour == null || colour.isByLayer
            ? null
            : CircleAvatar(radius: 14, backgroundColor: colourOf(colour)),
        onTap: () async {
          final c = await pickColour(context, current: colour ?? const RgbaColour(0), allowByLayer: true);
          if (c != null && context.mounted) setAll(l.opColour, (id) => doc.setColour(id, 'colour', c));
        },
      ),
      if (drawing) ...[
        DropdownButtonFormField<String>(
          key: const Key('prop-linetype'),
          initialValue: lt,
          decoration: InputDecoration(labelText: l.propLineType, isDense: true),
          items: [
            DropdownMenuItem(value: '', child: Text(l.byLayerOption)),
            for (final t in lineTypes) DropdownMenuItem(value: t, child: Text(t)),
          ],
          onChanged: (v) {
            if (v != null) setAll(l.opLineType, (id) => doc.setString(id, 'linetype', v));
          },
        ),
        const SizedBox(height: 8),
        DropdownButtonFormField<int>(
          key: const Key('prop-lineweight'),
          initialValue: lw,
          decoration: InputDecoration(labelText: l.propLineWeight, isDense: true),
          items: [
            DropdownMenuItem(value: -1, child: Text(l.byLayerOption)),
            for (final w in lineWeights) DropdownMenuItem(value: w, child: Text('${formatNumber(w / 100, 2)} mm')),
          ],
          onChanged: (v) {
            if (v != null) setAll(l.opLineWeight, (id) => doc.setInt(id, 'lineweight', v));
          },
        ),
        SwitchListTile(
          key: const Key('prop-construction'),
          contentPadding: EdgeInsets.zero,
          title: Text(l.propConstruction),
          value: construction ?? false,
          onChanged: (v) => setAll(l.opChange(l.propConstruction), (id) => doc.setBool(id, 'construction', v)),
        ),
      ],
    ];
  }
}

/// What the drawing holds, by type, with Select all; and each constraint, to reach the ones whose
/// glyphs are small, crowded or hidden.
class DraftObjectsPanel extends StatefulWidget {
  const DraftObjectsPanel({super.key, required this.session, this.onPicked});

  final DocumentSession session;

  /// After a constraint is chosen: a sheet over the drawing closes to show it.
  final VoidCallback? onPicked;

  @override
  State<DraftObjectsPanel> createState() => _DraftObjectsPanelState();
}

class _DraftObjectsPanelState extends State<DraftObjectsPanel> {
  bool _open = false;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = widget.session;
    final doc = s.document;
    final counts = [
      for (final t in [if (s.sheet != 0) ...sheetTypes, if (s.plans) ...planTypes, ...draftTypes])
        if (s.here(t) case final ids when ids.isNotEmpty) (type: t, ids: ids),
    ];
    if (counts.isEmpty) return ListView(padding: const EdgeInsets.all(16), children: [Text(l.draftNoObjects)]);
    final rules = [
      ...s.here('constraint'),
      ...s.here('projection'),
      for (final id in s.here('dimension'))
        if (doc.getBool(id, 'driving')) id,
    ];
    final selected = s.selection.toSet();
    return CustomScrollView(
      key: const Key('objectsPanel'),
      primary: true,
      slivers: [
        SliverList.list(
          children: [
            for (final c in counts)
              ListTile(
                key: Key('objects-${c.type}'),
                title: Text(typeLabel(l, c.type)),
                subtitle: Text('${c.ids.length}'),
                trailing: TextButton(
                  key: Key('select-${c.type}'),
                  onPressed: () => s.selection = [...s.selection, ...c.ids],
                  child: Text(l.selectAll),
                ),
              ),
            if (rules.isNotEmpty)
              Semantics(
                expanded: _open,
                child: ListTile(
                  key: const Key('objects-constraint'),
                  title: Text(l.constraintsList),
                  subtitle: Text('${rules.length}'),
                  trailing: Icon(_open ? Icons.expand_less : Icons.expand_more),
                  onTap: () => setState(() => _open = !_open),
                ),
              ),
          ],
        ),
        if (_open)
          SliverList.builder(
            itemCount: rules.length,
            itemBuilder: (context, i) => ListTile(
              key: Key('constraint-${rules[i]}'),
              contentPadding: const EdgeInsetsDirectional.only(start: 32, end: 16),
              title: Text(describeRule(l, doc, rules[i], (t) => typeLabel(l, t))),
              selected: selected.contains(rules[i]),
              onTap: () {
                s.selection = [rules[i]];
                widget.onPicked?.call();
              },
            ),
          ),
      ],
    );
  }
}

/// Named values for expressions (ADR-018). Editing one updates every field bound to it.
class VariablesPanel extends StatelessWidget {
  const VariablesPanel({super.key, required this.session});

  final DocumentSession session;

  String _value(DocumentSession s, int id) {
    final v = s.document.getNumber(id, 'value');
    final len = s.document.getInt(id, 'length'), ang = s.document.getInt(id, 'angle');
    if (len == 1 && ang == 0) return '${formatLength(v, s.units)} ${unitSuffix(s.units)}';
    if (len == 0 && ang == 1) return '${formatNumber(v)}°';
    return formatNumber(v);
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    final s = session;
    final vars = s.document.list('variable');
    return ListView(
      key: const Key('variablesPanel'),
      children: [
        if (vars.isEmpty) Padding(padding: const EdgeInsets.all(16), child: Text(l.noVariables)),
        for (final id in vars)
          ListTile(
            key: Key('variable-$id'),
            title: Text(s.nameOf(id)),
            subtitle: Text('${s.document.getString(id, 'expression')}   ${l.expressionValue(_value(s, id))}'),
            onTap: () async {
              final r = await variableDialog(
                context,
                name: s.nameOf(id),
                expression: s.document.getString(id, 'expression'),
              );
              if (r == null || !context.mounted) return;
              _guard(
                context,
                () => s.edit(l.opChangeVariable(r.name), () {
                  if (r.name != s.nameOf(id)) s.document.renameEntity(id, r.name);
                  s.document.setString(id, 'expression', r.expression);
                }),
              );
            },
            trailing: IconButton(
              tooltip: l.deleteWhat(s.nameOf(id)),
              icon: const Icon(Icons.delete_outline),
              onPressed: () => _guard(context, () => s.remove(l.opDelete(s.nameOf(id)), id)),
            ),
          ),
        Padding(
          padding: const EdgeInsets.all(12),
          child: OutlinedButton.icon(
            key: const Key('addVariable'),
            icon: const Icon(Icons.add),
            label: Text(l.addVariable),
            onPressed: () async {
              final r = await variableDialog(context);
              if (r == null || !context.mounted) return;
              _guard(
                context,
                () => s.edit(l.opAddVariable, () {
                  final v = s.document.createEntity('variable', name: r.name);
                  s.document.setString(v, 'expression', r.expression);
                }),
              );
            },
          ),
        ),
      ],
    );
  }
}

/// Name and expression of a variable.
Future<({String name, String expression})?> variableDialog(
  BuildContext context, {
  String name = '',
  String expression = '',
}) => showDialog<({String name, String expression})>(
  context: context,
  builder: (_) => _VariableDialog(name: name, expression: expression),
);

/// Owns its controllers: the route still builds during its exit animation.
class _VariableDialog extends StatefulWidget {
  const _VariableDialog({required this.name, required this.expression});

  final String name, expression;

  @override
  State<_VariableDialog> createState() => _VariableDialogState();
}

class _VariableDialogState extends State<_VariableDialog> {
  late final _name = TextEditingController(text: widget.name);
  late final _expression = TextEditingController(text: widget.expression);

  @override
  void dispose() {
    _name.dispose();
    _expression.dispose();
    super.dispose();
  }

  void _done() {
    if (_name.text.trim().isEmpty || _expression.text.trim().isEmpty) return;
    Navigator.of(context).pop((name: _name.text.trim(), expression: _expression.text.trim()));
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return AlertDialog(
      title: Text(widget.name.isEmpty ? l.addVariable : widget.name),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          TextField(
            key: const Key('variableName'),
            controller: _name,
            autofocus: widget.name.isEmpty,
            decoration: InputDecoration(labelText: l.variableName),
          ),
          TextField(
            key: const Key('variableExpression'),
            controller: _expression,
            autofocus: widget.name.isNotEmpty,
            decoration: InputDecoration(labelText: l.variableExpression),
            onSubmitted: (_) => _done(),
          ),
        ],
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(key: const Key('variableOk'), onPressed: _done, child: Text(l.ok)),
      ],
    );
  }
}

/// Offered as a room's finish. The engine knows the colours of these by their names (finishColour in
/// plan/mesh.cpp); any other text is as good, and gets a colour if a known word is in it.
const floorFinishes = [
  'Vitrified tiles', 'Ceramic tiles', 'Mosaic', 'Marble', 'Granite', 'Kota stone', 'Terrazzo', 'Oak', 'Teak', 'Laminate', //
  'Vinyl', 'Carpet', 'Cork', 'Concrete', 'Paving', 'Grass',
];

/// A layer's name, line type and line weight.
Future<void> layerDialog(BuildContext context, DocumentSession s, int id) async {
  final l = AppLocalizations.of(context);
  final doc = s.document;
  final r = await showDialog<({String name, String linetype, int lineweight})>(
    context: context,
    builder: (_) => _LayerDialog(
      name: s.nameOf(id),
      linetype: doc.getString(id, 'linetype'),
      lineweight: doc.getInt(id, 'lineweight'),
    ),
  );
  if (r == null || !context.mounted) return;
  _guard(
    context,
    () => s.edit(l.layerProperties, () {
      if (r.name.isNotEmpty && r.name != s.nameOf(id)) doc.renameEntity(id, r.name);
      if (r.linetype != doc.getString(id, 'linetype')) doc.setString(id, 'linetype', r.linetype);
      if (r.lineweight != doc.getInt(id, 'lineweight')) doc.setInt(id, 'lineweight', r.lineweight);
    }),
  );
}

class _LayerDialog extends StatefulWidget {
  const _LayerDialog({required this.name, required this.linetype, required this.lineweight});

  final String name, linetype;
  final int lineweight;

  @override
  State<_LayerDialog> createState() => _LayerDialogState();
}

class _LayerDialogState extends State<_LayerDialog> {
  late final _name = TextEditingController(text: widget.name);
  late String _lt = widget.linetype;
  late int _lw = widget.lineweight;

  @override
  void dispose() {
    _name.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return AlertDialog(
      title: Text(l.layerProperties),
      content: Column(
        mainAxisSize: MainAxisSize.min,
        children: [
          TextField(
            key: const Key('layerName'),
            controller: _name,
            decoration: InputDecoration(labelText: l.propName),
          ),
          const SizedBox(height: 8),
          DropdownButtonFormField<String>(
            key: const Key('layerLinetype'),
            initialValue: lineTypes.contains(_lt) ? _lt : null,
            decoration: InputDecoration(labelText: l.propLineType),
            items: [for (final t in lineTypes) DropdownMenuItem(value: t, child: Text(t))],
            onChanged: (v) => setState(() => _lt = v ?? _lt),
          ),
          const SizedBox(height: 8),
          DropdownButtonFormField<int>(
            key: const Key('layerLineweight'),
            initialValue: _lw,
            decoration: InputDecoration(labelText: l.propLineWeight),
            items: [
              DropdownMenuItem(value: -3, child: Text(l.defaultWeight)),
              for (final w in lineWeights) DropdownMenuItem(value: w, child: Text('${formatNumber(w / 100, 2)} mm')),
            ],
            onChanged: (v) => setState(() => _lw = v ?? _lw),
          ),
        ],
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
        FilledButton(
          key: const Key('layerOk'),
          onPressed: () => Navigator.of(context).pop((name: _name.text.trim(), linetype: _lt, lineweight: _lw)),
          child: Text(l.ok),
        ),
      ],
    );
  }
}

/// Phone sheet: layers and variables as two tabs; Plan adds the room schedule.
class LayersAndVariables extends StatelessWidget {
  const LayersAndVariables({super.key, required this.session, this.planning = false});

  final DocumentSession session;
  final bool planning;

  @override
  Widget build(BuildContext context) {
    final l = AppLocalizations.of(context);
    return DefaultTabController(
      length: planning ? 3 : 2,
      child: Column(
        children: [
          TabBar(
            tabs: [
              Tab(text: l.layers),
              Tab(key: const Key('variablesTab'), text: l.variables),
              if (planning) Tab(key: const Key('roomsTab'), text: l.rooms),
            ],
          ),
          Expanded(
            child: TabBarView(
              children: [
                LayersPanel(session: session),
                VariablesPanel(session: session),
                if (planning) RoomSchedulePanel(session: session),
              ],
            ),
          ),
        ],
      ),
    );
  }
}
