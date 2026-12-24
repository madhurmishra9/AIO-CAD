// SPDX-License-Identifier: GPL-3.0-or-later
// Goes through the app's screens, panels, tools and dialogs with sample documents, and checks each (M8).
import 'dart:async';
import 'dart:io';

import 'package:aio_cad/src/app.dart';
import 'package:aio_cad/src/draft/draft_view.dart';
import 'package:aio_cad/src/draft/tools.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aio_cad/src/ui/about_screen.dart';
import 'package:aio_cad/src/ui/guide_ui.dart';
import 'package:aio_cad/src/ui/report_screen.dart';
import 'package:flutter/semantics.dart' show SemanticsAction, SemanticsNode;
import 'package:flutter_test/flutter_test.dart';
import 'package:material_ui/material_ui.dart';
import 'package:path/path.dart' as p;

import 'pumps.dart';
import 'support.dart';

/// Taps need room: [least] both ways, unless the target is cut off by the edge of a list.
class _TapSize extends AccessibilityGuideline {
  const _TapSize(this.least);
  final double least;

  @override
  String get description => 'targets are at least $least wide and high';

  @override
  Evaluation evaluate(WidgetTester tester) {
    var result = const Evaluation.pass();
    void visit(SemanticsNode node) {
      node.visitChildren((c) {
        visit(c);
        return true;
      });
      final data = node.getSemanticsData();
      if (node.isMergedIntoParent ||
          data.flagsCollection.isHidden ||
          data.flagsCollection.isLink ||
          data.flagsCollection.isReadOnly || // text one can select
          !(data.hasAction(SemanticsAction.tap) || data.hasAction(SemanticsAction.longPress))) {
        return;
      }
      var box = node.rect;
      if (box.width >= least - 0.01 && box.height >= least - 0.01) return;
      for (SemanticsNode? n = node; n != null; n = n.parent) {
        if (n != node &&
            [
              SemanticsAction.scrollUp,
              SemanticsAction.scrollDown,
              SemanticsAction.scrollLeft,
              SemanticsAction.scrollRight,
            ].any((a) => n!.getSemanticsData().hasAction(a)) &&
            !(box.left > n.rect.left + 0.01 &&
                box.top > n.rect.top + 0.01 &&
                box.right < n.rect.right - 0.01 &&
                box.bottom < n.rect.bottom - 0.01)) {
          return;
        }
        if (n.transform case final t?) box = MatrixUtils.transformRect(t, box);
      }
      final names = {data.label, data.tooltip, data.value}.where((t) => t.isNotEmpty).join(' / ').replaceAll('\n', ' ');
      result += Evaluation.fail('small: "$names" ${node.rect.width.round()} x ${node.rect.height.round()}');
    }

    visit(tester.binding.renderViews.single.owner!.semanticsOwner!.rootSemanticsNode!);
    return result;
  }
}

/// What is wrong, with the first place it was seen.
class _Findings {
  final found = <String, String>{};
  String where = '';

  void add(String what) => found.putIfAbsent(what, () => where);

  void error(FlutterErrorDetails d) {
    final creator =
        RegExp(r'\((?:package:|file://\S*/lib/)(?:aio_cad/)?(\S+\.dart:\d+)').firstMatch(d.toString())?[1] ??
        RegExp(r'\w+\.dart:\d+:\d+').firstMatch(d.toString())?[0];
    add('${d.exceptionAsString().split('\n').first} $creator');
  }

  Future<void> check(WidgetTester tester, {required double? tapSize}) async {
    if (tapSize == null) {
      final e = await textContrastGuideline.evaluate(tester);
      for (final m in RegExp(r'label: "([^"]*)"[\s\S]*?found ([\d.]+) for a font size of ([\d.]+)').allMatches(e.reason ?? '')) {
        add('contrast: "${m[1]!.replaceAll('\n', ' ')}" ${m[2]} at ${m[3]}');
      }
      return;
    }
    for (final guide in <AccessibilityGuideline>[labeledTapTargetGuideline, _TapSize(tapSize)]) {
      for (final line in ((await guide.evaluate(tester)).reason ?? '').split('\n')) {
        if (line.startsWith('small')) add(line);
        if (line.contains('semantic label')) add('no name: ${line.replaceAll(RegExp(r'#\d+'), '')}');
      }
    }
  }
}

const _parts = {
  'body', 'sketch', 'extrude', 'revolve', 'hole', 'sweep', 'loft', 'fillet', 'chamfer', 'shell', 'draft', 'pattern', //
  'mirror', 'combine', 'imported', 'mesh', 'instance', 'mate',
};
const _unseen = {'document', 'layer', 'variable', 'block', 'sheet', 'assembly', 'dim_style', 'font', 'group', 'dxf_raw', 'level'};

/// [tapSize] is how large what can be tapped must be, with a name, and nothing may overflow. Without it, the
/// text's contrast is measured, which needs the tests' own font with its solid letters: at the edges of real
/// ones the colours mix.
Future<void> walkThrough(
  WidgetTester tester, {
  required Directory root,
  required Size size,
  double? tapSize,
  double text = 1,
  Brightness brightness = Brightness.light,
}) async {
  final phone = size.width < 600;
  final handle = tester.ensureSemantics();
  tester.view.physicalSize = size;
  tester.view.devicePixelRatio = 1;
  tester.platformDispatcher.textScaleFactorTestValue = text;
  tester.platformDispatcher.platformBrightnessTestValue = brightness;
  addTearDown(tester.view.reset);
  addTearDown(tester.platformDispatcher.clearAllTestValues);
  final services = await tester.runAsync(
    () => testServices(
      root: root,
      dialogs: FakeFileDialogs(savesInAppStorage: phone),
      autosaveInterval: const Duration(days: 1), // or it begins in the test's time, and waits for a real file
    ),
  );
  await tester.pumpWidget(AiocadApp(services: services!));
  final ws = tester.state<AiocadAppState>(find.byType(AiocadApp)).workspace;
  ws.presentJob = <T>(job, label) => job.result;
  await tester.runAsync(ws.refreshLists);
  await settle(tester);

  final findings = _Findings();
  final before = FlutterError.onError;
  FlutterError.onError = tapSize == null ? (_) {} : findings.error;
  addTearDown(() => FlutterError.onError = before);
  Future<void> look(String where) {
    findings.where = where;
    return findings.check(tester, tapSize: tapSize);
  }

  Future<void> wait() async {
    await tester.pump(const Duration(milliseconds: 10));
    await tester.pump(const Duration(milliseconds: 500));
    await tester.runAsync(() => Future<void>.delayed(const Duration(milliseconds: 5)));
    await tester.pump(const Duration(milliseconds: 500));
  }

  final been = <String>{};
  NavigatorState navigator() => tester.state<NavigatorState>(find.byType(Navigator).first);
  void closeAll() => navigator().popUntil((r) => r.isFirst);
  Future<bool> tap(String key) async {
    final f = find.byKey(Key(key));
    if (f.evaluate().isEmpty) return false;
    await tester.ensureVisible(f.first);
    await tester.pump();
    await tester.tap(f.first, warnIfMissed: false);
    await wait();
    return true;
  }

  /// Looks at what opens when [key] is tapped, scrolled to its end too, and closes it.
  Future<void> opened(String key, String where) async {
    findings.where = where;
    if (!await tap(key)) return;
    await look(where);
    for (final e in find.byType(Scrollable).evaluate().toList().reversed) {
      final position = ((e as StatefulElement).state as ScrollableState).position;
      if (position.axis == Axis.vertical && position.hasContentDimensions && position.maxScrollExtent > 0 && e.mounted) {
        position.jumpTo(position.maxScrollExtent);
        await tester.pump();
        await look('$where, at its end');
        break;
      }
    }
    closeAll();
    await wait();
  }

  Future<void> panels(String where) async {
    for (final (panel, sheet) in [
      ('propertiesTab', 'propertiesSheet'),
      ('objectsTab', 'objectsSheet'),
      ('layersTab', 'layersSheet'),
      ('variablesTab', null),
      ('roomsTab', null),
      (null, 'drawSheet'),
    ]) {
      if ((phone ? sheet : panel) case final key?) await opened(key, '$where, $key');
    }
    if (phone && await tap('layersSheet')) {
      for (final tab in ['variablesTab', 'roomsTab']) {
        if (await tap(tab)) await look('$where, $tab');
      }
      closeAll();
      await wait();
    }
  }

  await look('start');
  for (final (where, page) in [
    ('guide', const GuideScreen()),
    for (final page in guidePages) ('guide, $page', GuidePage(page: page)),
    ('about', AboutScreen(workspace: ws)),
    ('log', ReportScreen(services: ws.services, crash: false)),
    ('crash note', ReportScreen(services: ws.services, crash: true)),
  ]) {
    unawaited(tester.state<NavigatorState>(find.byType(Navigator).first).push(MaterialPageRoute<void>(builder: (_) => page)));
    await wait();
    await look(where);
    closeAll();
    await wait();
  }
  final corpus = p.join('..', 'core', 'fuzz', 'corpus', 'load');
  for (final (name, modes) in [
    ('seed5', [WorkMode.part, WorkMode.draft]),
    ('seed2', [WorkMode.draft]),
    ('seed3', [WorkMode.plan]),
    ('seed4', [WorkMode.draft]),
    ('seed-schema6', [WorkMode.plan]),
  ]) {
    final bytes = File(p.join(corpus, '$name.aiocad')).readAsBytesSync();
    final s = (await tester.runAsync(() => ws.openBytes(name, bytes, '')))!;
    await wait();
    final doc = s.document;
    for (final mode in modes) {
      if (s.mode != mode) {
        await tester.tap(
          find.text(switch (mode) {
            WorkMode.part => 'Part',
            WorkMode.draft => 'Draft',
            _ => 'Plan',
          }).first,
        );
        await wait();
      }
      for (final space in [0, ...doc.list('sheet'), if (mode == WorkMode.part) ...doc.list('assembly')]) {
        if (space != 0) {
          if (doc.entityType(space) == 'sheet') {
            s.sheet = space;
          } else {
            s.assembly = space;
          }
          await wait();
        }
        final here = '$name ${mode.name}${space == 0 ? '' : ' ${doc.entityType(space)}'}';
        await look(here);
        await panels(here);
        final view = find.byType(DraftViewport);
        // One of each type, selected.
        for (final id in doc.list()) {
          final type = doc.entityType(id);
          final shown = view.evaluate().isNotEmpty
              ? doc.listIn(type, s.space).contains(id) && !_unseen.contains(type) && !_parts.contains(type)
              : _parts.contains(type);
          if (!shown || !been.add('$type ${mode == WorkMode.part} $space')) continue;
          s.selection = [id];
          await wait();
          final where = '$here, $type';
          if (phone) {
            await opened('propertiesSheet', where);
          } else {
            await tap('propertiesTab');
            await look(where);
          }
        }
        s.selection = const [];
        await wait();
        if (!been.add('${mode.name} ${space == 0 ? '' : doc.entityType(space)} ${s.plans}')) continue;
        await opened('menu', '$here, menu');
        for (final item in [
          'menu-export',
          'menu-units',
          'menu-dimstyle',
          'menu-purge',
          'menu-guide',
          'menu-keys',
          'menu-new-sheet',
          'menu-new-assembly',
        ]) {
          if (await tap('menu') && find.byKey(Key(item)).evaluate().isNotEmpty) {
            await opened(item, '$here, $item');
          }
          closeAll();
          await wait();
        }
        for (final item in ['sheetMenu', 'assemblyMenu', 'sheetList', 'floorSwitcher']) {
          await opened(item, '$here, $item');
        }
        if (view.evaluate().isNotEmpty) {
          final draft = tester.widget<DraftViewport>(view).draft;
          for (final kind in DraftToolKind.values) {
            try {
              draft.start(kind);
            } on Object {
              continue; // not for what is shown
            }
            await wait();
            await look('$here, ${kind.name}');
            closeAll();
            draft.escape();
            await wait();
          }
        }
      }
    }
    await tester.runAsync(() => ws.close(s));
    await wait();
  }
  handle.dispose();
  FlutterError.onError = before;
  final list = [for (final MapEntry(:key, :value) in findings.found.entries) '$key  <- $value']..sort();
  expect(list, isEmpty, reason: list.join('\n'));
}
