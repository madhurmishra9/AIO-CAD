// SPDX-License-Identifier: GPL-3.0-or-later
// Draft input: coordinate parsing, tracking, arc geometry, and the tools driven by typed input
// (the engine document; no native viewport under `flutter test`, so no object snaps here).
//   AIOCAD_CORE_LIB=$PWD/../build/core/libaiocad_core.so flutter test test/draft_test.dart
import 'dart:math' as math;

import 'package:aio_cad/l10n/app_localizations.dart';
import 'package:aio_cad/src/draft/coords.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/tools.dart';
import 'package:aio_cad/src/model/session.dart';
import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:flutter/widgets.dart' show Locale;
import 'package:flutter_test/flutter_test.dart';

/// Numbers only; angles in degrees: enough for the parser's structure.
double _plain(String t, ExprExpect e) => double.parse(t.trim());

class _Host implements ToolHost {
  _Host(this.session);

  @override
  final DocumentSession session;

  @override
  final AppLocalizations strings = lookupAppLocalizations(const Locale('en'));

  ({String text, double height})? nextText;

  @override
  Future<({String text, double height})?> askText(double defaultHeight) async => nextText;
}

void main() {
  group('coordinates', () {
    test('absolute, relative, polar and distance', () {
      expect((parsePointInput('10,20', _plain) as AbsolutePoint).point, const Point2(10, 20));
      expect((parsePointInput(' @-5, 2.5 ', _plain) as RelativePoint).delta, const Point2(-5, 2.5));
      final polar = (parsePointInput('@10<90', _plain) as RelativePoint).delta;
      expect(polar.x, closeTo(0, 1e-12));
      expect(polar.y, closeTo(10, 1e-12));
      expect((parsePointInput('10<0', _plain) as AbsolutePoint).point, const Point2(10, 0));
      expect((parsePointInput('42', _plain) as DistanceInput).distance, 42);
      expect(parsePointInput('close', _plain), isNull);
      expect(parsePointInput('', _plain), isNull);
      expect(() => parsePointInput('1,2,3', _plain), throwsA(isA<ExpressionError>()));
      expect(() => parsePointInput('@5', _plain), throwsA(isA<ExpressionError>()));
    });

    test('commas inside parentheses belong to the expression', () {
      final seen = <String>[];
      double rec(String t, ExprExpect e) {
        seen.add(t);
        return 1;
      }

      parsePointInput('max(1,2),3', rec);
      expect(seen, ['max(1,2)', '3']);
    });

    test('polar tracking keeps the projection onto the ray', () {
      const o = Point2(0, 0);
      final p = trackPolar(o, const Point2(10, 1), 90);
      expect(p, const Point2(10, 0));
      final q = trackPolar(o, const Point2(1, 10), 90);
      expect(q.x, closeTo(0, 1e-12));
      expect(q.y, closeTo(10, 1e-12));
      // 45° steps, within 2°: (10, 9.8) is at 44.4°, so it tracks.
      final r = trackPolar(o, const Point2(10, 9.8), 45, withinDeg: 2);
      expect(r.x, closeTo(r.y, 1e-12));
      // 30° off any 45° step: left alone.
      expect(trackPolar(o, const Point2(10, 3), 45, withinDeg: 2), const Point2(10, 3));
    });
  });

  group('geometry', () {
    test('circle and arc through three points', () {
      final c = circleThrough(const Point2(1, 0), const Point2(0, 1), const Point2(-1, 0))!;
      expect(c.centre.x, closeTo(0, 1e-12));
      expect(c.centre.y, closeTo(0, 1e-12));
      expect(c.radius, closeTo(1, 1e-12));
      expect(circleThrough(const Point2(0, 0), const Point2(1, 1), const Point2(2, 2)), isNull);
      // Counter-clockwise from (1,0) over the top to (-1,0).
      final up = arcThrough(const Point2(1, 0), const Point2(0, 1), const Point2(-1, 0))!;
      expect(up.start, closeTo(0, 1e-12));
      expect(up.sweep, closeTo(math.pi, 1e-12));
      // Through the bottom: clockwise.
      final down = arcThrough(const Point2(1, 0), const Point2(0, -1), const Point2(-1, 0))!;
      expect(down.sweep, closeTo(-math.pi, 1e-12));
      // A short arc that crosses angle 0.
      final s = math.sqrt(0.5);
      final across = arcThrough(Point2(s, -s), const Point2(1, 0), Point2(s, s))!;
      expect(across.sweep, closeTo(math.pi / 2, 1e-12));
    });
  });

  final engineSkip = AiocadCore.instance == null;
  group('tools', skip: engineSkip ? 'needs AIOCAD_CORE_LIB' : false, () {
    late DocumentSession s;
    late _Host host;
    late AiocadViewportController viewport;
    late DraftController d;

    setUp(() {
      s = DocumentSession(document: AiocadDocument.create(AiocadCore.instance!), title: 'Test');
      host = _Host(s);
      viewport = AiocadViewportController();
      d = DraftController(
        host: host,
        viewport: viewport,
        evaluate: (t, e) => AiocadCore.instance!.evaluate(t, document: s.document, expect: e).value,
      );
    });
    tearDown(() {
      d.dispose();
      viewport.dispose();
      s.dispose();
    });

    List<int> all(String type) => s.document.list(type);
    Point2 pt(int id, String p) => s.document.getPoint(id, p);

    test('LINE with absolute, relative and polar input, Undo and Close', () {
      expect(d.submit('L'), isTrue);
      expect(d.tool?.kind, DraftToolKind.line);
      expect(d.submit('0,0'), isTrue);
      expect(d.submit('@100,0'), isTrue);
      expect(d.submit('@50<90'), isTrue);
      expect(all('line'), hasLength(2));
      expect(pt(all('line')[1], 'end').x, closeTo(100, 1e-9));
      expect(pt(all('line')[1], 'end').y, closeTo(50, 1e-9));
      expect(d.submit('u'), isTrue); // the tool's Undo, not a circle or the document's undo
      expect(all('line'), hasLength(1));
      expect(d.submit('@0,80'), isTrue);
      expect(d.tool!.options.map((o) => o.keyword), contains('Close'));
      expect(d.submit('c'), isTrue); // Close, not Circle
      expect(d.tool, isNull);
      final lines = all('line');
      expect(lines, hasLength(3));
      expect(pt(lines.last, 'end'), const Point2(0, 0));
      // Each segment was its own transaction.
      s.undo();
      expect(all('line'), hasLength(2));
    });

    test('typed values have units and variables; errors keep the tool', () {
      s.edit('Variable', () {
        final v = s.document.createEntity('variable', name: 'w');
        s.document.setString(v, 'expression', '120mm');
      });
      d.submit('line');
      d.submit('1in,0');
      expect(d.submit('@w/2,0'), isTrue);
      final l = all('line').single;
      expect(pt(l, 'start').x, closeTo(25.4, 1e-9));
      expect(pt(l, 'end').x, closeTo(85.4, 1e-9));
      expect(d.submit('@nope,0'), isFalse);
      expect(d.message, isNotNull);
      expect(d.tool, isNotNull);
      expect(d.submit('frob'), isFalse); // a word that isn't an option, alias or variable
      d.escape();
      expect(d.tool, isNull);
      expect(d.submit('frob'), isFalse);
      expect(d.message, contains('frob'));
    });

    test('direct distance follows the cursor direction', () {
      d.submit('l');
      d.submit('10,10');
      d.aim(const Point2(10, 500)); // straight up from the last point
      expect(d.submit('30'), isTrue);
      final l = all('line').single;
      expect(pt(l, 'end').x, closeTo(10, 1e-9));
      expect(pt(l, 'end').y, closeTo(40, 1e-9));
    });

    test('CIRCLE by radius and by diameter, ARC, RECTANGLE, POLYLINE, POINT, TEXT', () async {
      d.submit('c');
      d.submit('0,0');
      d.submit('25');
      expect(s.document.getNumber(all('circle').single, 'radius'), 25);
      d.submit('circle');
      d.submit('100,0');
      d.submit('d');
      expect(d.tool!.prompt, host.strings.promptDiameter);
      d.submit('30');
      expect(s.document.getNumber(all('circle')[1], 'radius'), 15);

      d.submit('a');
      d.submit('10,0');
      d.submit('0,10');
      d.submit('-10,0');
      final arc = all('arc').single;
      expect(s.document.getNumber(arc, 'radius'), closeTo(10, 1e-9));
      expect(s.document.getNumber(arc, 'start_angle'), closeTo(0, 1e-9));
      expect(s.document.getNumber(arc, 'end_angle'), closeTo(180, 1e-9));

      d.submit('rec');
      d.submit('0,0');
      expect(d.submit('0,5'), isFalse); // flat
      d.submit('@40,20');
      final rect = all('polyline').single;
      expect(s.document.getBool(rect, 'closed'), isTrue);
      expect(s.document.getPoints(rect, 'vertices')[2], const PointW(40, 20));

      d.submit('pl');
      d.submit('0,0');
      d.submit('10,0');
      d.submit('10,10');
      d.enter();
      expect(all('polyline'), hasLength(2));
      expect(s.document.getBool(all('polyline')[1], 'closed'), isFalse);

      d.submit('po');
      d.submit('5,5');
      d.submit('6,6');
      d.escape();
      expect(all('point'), hasLength(2));

      host.nextText = (text: 'Hello', height: 3.5);
      d.submit('t');
      d.submit('0,-20');
      await (d.tool as TextTool).pending;
      final t = all('text').single;
      expect(s.document.getString(t, 'text'), 'Hello');
      expect(s.document.getNumber(t, 'height'), 3.5);
    });

    test('ortho constrains the cursor; typed coordinates ignore it', () {
      d.toggle(ortho: true, osnap: false);
      d.submit('l');
      d.submit('0,0');
      d.aim(const Point2(100, 7));
      expect(d.submit('50'), isTrue); // distance along the ortho direction
      expect(pt(all('line').single, 'end'), const Point2(50, 0));
      d.submit('@10,10');
      expect(pt(all('line')[1], 'end'), const Point2(60, 10));
    });
  });
}
