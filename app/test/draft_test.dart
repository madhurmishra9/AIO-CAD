// SPDX-License-Identifier: GPL-3.0-or-later
// Draft input: coordinate parsing, tracking, arc geometry, and the tools driven by typed input
// (the engine document; no native viewport under `flutter test`, so no object snaps here).
//   AIOCAD_CORE_LIB=$PWD/../build/core/libaiocad_core.so flutter test test/draft_test.dart
import 'dart:io';
import 'dart:math' as math;
import 'dart:typed_data';

import 'package:aio_cad/l10n/app_localizations.dart';
import 'package:aio_cad/src/draft/auto_rules.dart';
import 'package:aio_cad/src/draft/clipboard.dart';
import 'package:aio_cad/src/draft/coords.dart';
import 'package:aio_cad/src/draft/draft_controller.dart';
import 'package:aio_cad/src/draft/grips.dart';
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

  HatchFill? nextFill;

  @override
  Future<HatchFill?> askHatchFill(HatchFill current) async => nextFill;

  String? nextName;

  @override
  Future<String?> askName(String title, String initial) async => nextName;

  LibraryPick? nextPick;

  PickedPicture? nextPicture;

  /// What to link to next, by path ('' for the one the user picks).
  LinkedFile? Function(String? path) nextLink = (_) => null;

  @override
  Future<LinkedFile?> readLink(String? path) async => nextLink(path);

  @override
  Future<PickedPicture?> pickPicture() async => nextPicture;

  @override
  Future<LibraryPick?> pickLibraryItem({required bool symbols}) async => nextPick;

  /// Picks from what was found; by default all of it.
  List<RuleSuggestion>? Function(List<RuleSuggestion>) review = (found) => found;

  @override
  Future<List<RuleSuggestion>?> reviewRules(List<int> ids) async =>
      review(await session.document.inferRules(ids, distance: 0.5, angle: 1).result);

  /// What to type into the plan dimension that was tapped, and which end moves.
  double? nextLength;
  PlanDimension? tapped;

  @override
  Future<void> editPlanDimension(PlanDimension dimension) async {
    tapped = dimension;
    if (nextLength case final v?) session.edit('len', () => session.document.setPlanDimension(dimension, v));
  }

  @override
  final AiocadViewportController viewport = AiocadViewportController();

  int? askedLost;
  bool loseRules = true;

  @override
  Future<bool> confirmLostRules(int n) async {
    askedLost = n;
    return loseRules;
  }

  @override
  double pixelSize = 0.5;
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

    test('the M2 demo: feet and inches typed, in ft-in units (docs/demos/M2.md)', () {
      s.setUnits('Units', 'ft-in');
      d.submit('rec');
      d.submit('0,0');
      expect(d.submit("@20',30'"), isTrue);
      final outline = all('polyline').single;
      final pts = s.document.getPoints(outline, 'vertices');
      expect(pts.map((p) => p.x).reduce(math.max), closeTo(20 * 304.8, 1e-9));
      expect(pts.map((p) => p.y).reduce(math.max), closeTo(30 * 304.8, 1e-9));
      d.submit('o');
      expect(d.submit('9in'), isTrue);
      (d.tool as OffsetTool).pickEntity(outline, const Point2(3048, 0));
      expect(d.submit("10',15'"), isTrue);
      d.enter();
      expect(all('polyline'), hasLength(2));
      d.submit('dli');
      d.submit('0,0');
      d.submit("20',0");
      d.submit("10',-3'");
      expect(s.document.dimensionText(all('dimension').single).text, "20'-0\"");
    });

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

    test('ELLIPSE, SPLINE, POLYGON, SLOT, and ARC by its centre or its radius', () {
      double number(int id, String p) => s.document.getNumber(id, p);
      void near(Point2 a, double x, double y) {
        expect(a.x, closeTo(x, 1e-9));
        expect(a.y, closeTo(y, 1e-9));
      }

      d.submit('el');
      d.submit('10,0');
      d.submit('@20,0');
      expect(d.submit('0'), isFalse); // flat
      expect(d.submit('5'), isTrue);
      var e = all('ellipse').single;
      expect(pt(e, 'major'), const Point2(20, 0));
      expect(number(e, 'ratio'), 0.25);
      d.submit('el'); // the other way round: the second axis is the longer one
      d.submit('0,0');
      d.submit('@4,0');
      d.submit('3,8');
      e = all('ellipse')[1];
      near(pt(e, 'major'), 0, 8);
      expect(number(e, 'ratio'), 0.5);

      // Through its points, evenly bent; Undo takes the last one back.
      d.submit('spl');
      for (final p in ['0,0', '10,10', '99,99']) {
        d.submit(p);
      }
      d.submit('u');
      d.submit('20,0');
      expect(d.tool!.preview(const Point2(30, 5)), isNotEmpty);
      d.enter();
      var c = all('spline').single;
      var poles = s.document.getPoints(c, 'poles');
      expect(poles, hasLength(6));
      near(Point2(poles[2].x, poles[2].y), 10 - 10 / 3, 10); // level at its top
      near(Point2(poles[5].x, poles[5].y), 20, 0);
      expect(s.document.getBool(c, 'closed'), isFalse);

      // Closed: smooth all round, so a square's points give a curve with four equal quarters.
      d.submit('spline');
      for (final p in ['10,0', '0,10', '-10,0', '0,-10']) {
        d.submit(p);
      }
      d.submit('c');
      c = all('spline')[1];
      poles = s.document.getPoints(c, 'poles');
      expect(s.document.getBool(c, 'closed'), isTrue);
      expect(poles, hasLength(10));
      near(Point2(poles[0].x, poles[0].y), 10, 0);
      near(Point2(poles[9].x, poles[9].y), 10, 0);
      expect(poles[1].x, closeTo(10, 1e-9));
      expect(poles[1].y, closeTo(5, 1e-9)); // tangent 3/2 of the chord's rise over a third
      expect(poles[8].y, closeTo(-5, 1e-9));

      d.submit('spline'); // near its points
      d.submit('n');
      for (final p in ['0,0', '10,10', '20,0', '30,10', '40,0']) {
        d.submit(p);
      }
      d.enter();
      c = all('spline')[2];
      expect(s.document.getPoints(c, 'poles'), hasLength(5));
      expect(s.document.getNumbers(c, 'knots'), [0, 0, 0, 0, 1, 2, 2, 2, 2]);

      d.submit('pol');
      expect(d.submit('2'), isFalse);
      expect(d.submit('4'), isTrue);
      d.submit('0,0');
      d.submit('10,0');
      var v = s.document.getPoints(all('polyline').single, 'vertices');
      expect(v, hasLength(4));
      near(Point2(v[1].x, v[1].y), 0, 10);
      d.submit('pol'); // as many sides as before
      d.enter();
      d.submit('0,0');
      d.submit('s');
      d.submit('10,0');
      v = s.document.getPoints(all('polyline')[1], 'vertices');
      near(Point2(v[0].x, v[0].y), 10, -10);
      near(Point2(v[2].x, v[2].y), -10, 10);

      d.submit('slot');
      d.submit('0,0');
      d.submit('30,0');
      expect(d.tool!.preview(const Point2(40, 0)), hasLength(4));
      d.submit('5');
      final slot = all('polyline')[2];
      expect(s.document.getBool(slot, 'closed'), isTrue);
      expect(s.document.getPoints(slot, 'vertices'), const [
        PointW(0, -5), PointW(30, -5, 1), PointW(30, 5), PointW(0, 5, 1), //
      ]);

      d.submit('a');
      d.submit('c');
      d.submit('0,0');
      d.submit('10,0');
      d.submit('0,-3'); // three quarters, counter-clockwise
      var arc = all('arc').single;
      expect(number(arc, 'radius'), 10);
      expect(number(arc, 'end_angle') - number(arc, 'start_angle'), closeTo(270, 1e-9));
      d.submit('a');
      d.submit('10,0');
      d.submit('r');
      d.submit('0,10');
      expect(d.submit('5'), isFalse); // too far apart for it
      d.submit('10');
      arc = all('arc')[1];
      near(pt(arc, 'centre'), 0, 0);
      expect(number(arc, 'end_angle') - number(arc, 'start_angle'), closeTo(90, 1e-9));
      d.submit('a');
      d.submit('10,0');
      d.submit('r');
      d.submit('0,10');
      d.submit('-10'); // the long way round
      arc = all('arc')[2];
      near(pt(arc, 'centre'), 10, 10);
      expect(number(arc, 'end_angle') - number(arc, 'start_angle'), closeTo(270, 1e-9));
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

    int line(double x0, double y0, double x1, double y1) => s.edit('line', () {
      final id = s.document.createEntity('line');
      s.document.setPoint(id, 'start', Point2(x0, y0));
      s.document.setPoint(id, 'end', Point2(x1, y1));
      return id;
    });

    void near(Point2 p, Point2 q) {
      expect(p.x, closeTo(q.x, 1e-9), reason: '$p vs $q');
      expect(p.y, closeTo(q.y, 1e-9), reason: '$p vs $q');
    }

    test('Move noun-verb and verb-noun; Copy repeats; Erase and undo', () {
      final a = line(0, 0, 10, 0);
      s.selection = [a];
      d.submit('m');
      expect(d.tool!.selecting, isFalse); // the selection was made first
      d.submit('0,0');
      d.submit('@5,5');
      expect(d.tool, isNull);
      near(pt(a, 'start'), const Point2(5, 5));
      expect(s.selection, [a]);

      s.selection = const [];
      d.submit('move');
      expect(d.tool!.selecting, isTrue);
      expect(d.tool!.prompt, host.strings.promptSelectObjects);
      s.selection = [a]; // what clicks and boxes would do
      d.enter();
      expect(d.tool!.selecting, isFalse);
      d.submit('5,5');
      d.submit('0,0');
      near(pt(a, 'start'), const Point2(0, 0));

      d.submit('co');
      d.submit('0,0');
      d.submit('@0,10');
      d.submit('@0,20');
      d.enter();
      expect(all('line'), hasLength(3));
      expect(s.selection, [a]);

      d.submit('e');
      expect(d.tool, isNull);
      expect(s.document.exists(a), isFalse);
      expect(s.selection, isEmpty);
      d.submit('u');
      expect(s.document.exists(a), isTrue);
    });

    test('Rotate reads degrees, Scale a plain factor whatever the units; Mirror keeps or erases', () {
      s.setUnits('Units', 'in');
      final a = line(0, 0, 25.4, 0);
      s.selection = [a];
      d.submit('ro');
      d.submit('0,0');
      d.submit('90');
      near(pt(a, 'end'), const Point2(0, 25.4));
      d.submit('sc');
      d.submit('0,0');
      d.submit('2');
      near(pt(a, 'end'), const Point2(0, 50.8));
      expect(d.submit('sc'), isTrue);
      d.submit('0,0');
      expect(d.submit('0'), isFalse);
      expect(d.message, host.strings.draftScalePositive);
      d.escape();

      d.submit('mi');
      d.submit('-1,0');
      d.submit('-1,10');
      expect(d.tool!.options.map((o) => o.keyword), ['Yes', 'No']);
      d.enter(); // <No>: keep the source
      expect(all('line'), hasLength(2));
      final copy = s.selection.single;
      expect(copy, isNot(a));
      near(pt(copy, 'end'), const Point2(-50.8, 50.8)); // typed points are in inches too
      s.selection = [copy];
      d.submit('mi');
      d.submit('0,-1');
      d.submit('10,-1');
      d.submit('y'); // erase the source: mirrored in place, same entity
      expect(all('line'), hasLength(2));
      near(pt(copy, 'end'), const Point2(-50.8, -101.6));
    });

    test('Offset, Trim, Extend and Fillet through entity picks', () {
      final h = line(0, 0, 100, 0);
      final v = line(50, -50, 50, 50);
      d.submit('o');
      d.submit('10');
      expect(d.tool!.picksEntity, isTrue);
      (d.tool as OffsetTool).pickEntity(h, const Point2(20, 0));
      expect(d.tool!.picksEntity, isFalse);
      d.submit('20,30'); // the side
      expect(all('line'), hasLength(3));
      final off = all('line').last;
      near(pt(off, 'start'), const Point2(0, 10));
      d.enter();
      // The next Offset offers the last distance.
      d.submit('o');
      expect(d.tool!.prompt, host.strings.promptOffsetDistanceLast('10'));
      d.escape();

      d.submit('tr');
      (d.tool as TrimExtendTool).pickEntity(h, const Point2(80, 0));
      near(pt(h, 'end'), const Point2(50, 0));
      d.enter();

      final short = line(0, 30, 30, 30);
      d.submit('ex');
      (d.tool as TrimExtendTool).pickEntity(short, const Point2(28, 30));
      near(pt(short, 'end'), const Point2(50, 30));
      final far = line(60, 100, 70, 100);
      d.submit('ex');
      expect(() => (d.tool as TrimExtendTool).pickEntity(far, const Point2(69, 100)), throwsStateError);
      d.escape();

      final a = line(0, -20, 40, -20);
      final b = line(45, -60, 45, -25);
      d.submit('f');
      expect(d.submit('r'), isTrue);
      d.submit('5');
      (d.tool as FilletTool).pickEntity(a, const Point2(10, -20));
      final arcsBefore = all('arc').length;
      (d.tool as FilletTool).pickEntity(b, const Point2(45, -50));
      expect(all('arc'), hasLength(arcsBefore + 1));
      expect(s.document.getNumber(all('arc').last, 'radius'), closeTo(5, 1e-9));
      expect(d.tool!.done, isTrue);
      expect(v, isNonZero);
    });

    test('Chamfer asks for its distances, then cuts one corner or all', () {
      final a = line(0, 0, 100, 0), b = line(0, 0, 0, 100);
      ChamferTool.first = ChamferTool.second = 0;
      d.submit('cha');
      expect(d.tool!.picksEntity, isFalse); // there are no distances yet
      d.submit('10');
      expect(d.tool!.prompt, contains('<10>'));
      d.submit('20');
      (d.tool as ChamferTool).pickEntity(a, const Point2(50, 0));
      (d.tool as ChamferTool).pickEntity(b, const Point2(0, 50));
      expect(d.tool!.done, isTrue);
      near(pt(a, 'start'), const Point2(10, 0));
      near(pt(b, 'start'), const Point2(0, 20));
      expect(all('line'), hasLength(3));
      // The distances are remembered; the second one is like the first unless given.
      d.submit('cha');
      expect(d.tool!.picksEntity, isTrue);
      d.submit('d');
      d.submit('5');
      d.enter();
      expect((ChamferTool.first, ChamferTool.second), (5, 5));
      d.submit('d');
      expect(d.submit('-3'), isFalse);
      d.escape();

      s.selection = [a, b, all('line').last];
      d.start(DraftToolKind.join);
      final pl = all('polyline').single;
      expect(s.selection, [pl]);
      d.submit('cha');
      d.submit('a');
      (d.tool as ChamferTool).pickEntity(pl, const Point2(50, 0));
      expect(s.document.getPoints(pl, 'vertices'), hasLength(6));
    });

    test('Break, Join and Match properties', () {
      final a = line(0, 0, 100, 0);
      d.submit('br');
      (d.tool as BreakTool).pickEntity(a, const Point2(50, 0));
      d.submit('40,0');
      expect(d.tool!.preview(const Point2(60, 0)), hasLength(2));
      d.submit('60,0');
      expect(all('line'), hasLength(2));
      near(pt(a, 'end'), const Point2(40, 0));
      expect(d.tool, isNull);
      // At one place.
      d.submit('break');
      (d.tool as BreakTool).pickEntity(a, const Point2(20, 0));
      d.submit('20,0');
      d.submit('o');
      expect(all('line'), hasLength(3));
      // Lines in line, over the gap; what can't be joined stays, and it says so.
      final [l0, l1, l2] = all('line');
      s.selection = [l0, l1, l2];
      d.submit('j');
      expect(s.selection, [l0]);
      near(pt(l0, 'end'), const Point2(100, 0));
      final up = line(100, 0, 100, 50), lone = line(500, 500, 600, 600);
      s.selection = [l0, up, lone];
      d.submit('j');
      expect(d.message, contains("1 object doesn't touch"));
      expect(all('polyline'), hasLength(1));
      s.selection = [lone];
      d.submit('j');
      expect(d.message, contains('two or more'));

      final pl = all('polyline').single;
      s.edit('look', () => s.document.setInt(pl, 'lineweight', 70));
      s.selection = [pl];
      d.submit('ma'); // it is what they get the look of
      expect(d.tool!.selecting, isTrue);
      s.selection = [lone];
      d.enter();
      expect(s.document.getInt(lone, 'lineweight'), 70);
      expect(d.tool, isNull);
      // Selected before: they get it.
      final m = line(0, 0, 1, 1), n = line(0, 0, 2, 2);
      s.selection = [m, n];
      d.submit('ma');
      expect(d.tool!.picksEntity, isTrue);
      (d.tool as MatchTool).pickEntity(lone, const Point2(500, 500));
      expect(s.document.getInt(n, 'lineweight'), 70);
    });

    test('Array in rows and columns, and around a point', () {
      final a = line(10, 20, 15, 20);
      s.selection = [a];
      d.submit('ar');
      expect(d.tool!.valueExpect, ExprExpect.number);
      expect(d.submit('2.5'), isFalse);
      d.submit('3');
      d.submit('2');
      expect(d.tool!.preview(const Point2(20, 30)), hasLength(5));
      d.submit('100,50'); // typed, it is the spacing
      expect(all('line'), hasLength(6));
      near(pt(all('line').last, 'start'), const Point2(210, 70));
      s.undo();
      expect(all('line'), hasLength(1));

      d.start(DraftToolKind.array);
      d.enter(); // 3 columns again
      d.submit('1');
      d.submit('30');
      expect(d.tool, isNull);
      near(pt(all('line').last, 'start'), const Point2(70, 20));
      s.undo();

      // Clicked, a point is where the next copy's corner goes.
      s.selection = [a];
      d.start(DraftToolKind.array);
      d.enter();
      d.submit('2');
      d.tool!.point(const Point2(110, 70));
      near(pt(all('line').last, 'start'), const Point2(210, 70));
      s.undo();

      s.selection = [a];
      d.start(DraftToolKind.array);
      d.submit('a');
      d.submit('0,0');
      d.submit('4');
      expect(d.tool!.valueExpect, ExprExpect.angle);
      d.enter();
      expect(all('line'), hasLength(4));
      near(pt(all('line')[1], 'start'), const Point2(-20, 10));
      s.undo();
      // Upright, over part of a circle.
      s.selection = [a];
      d.start(DraftToolKind.array);
      d.submit('around');
      d.submit('0,0');
      d.submit('u');
      d.submit('3');
      d.submit('180');
      expect(all('line'), hasLength(3));
      final end = all('line').last;
      near(pt(end, 'end') - pt(end, 'start'), const Point2(5, 0));
      near(pt(end, 'start'), const Point2(-15, -20));
      ArrayTool.upright = false;
      // One of it isn't an array.
      s.selection = [a];
      d.start(DraftToolKind.array);
      d.submit('1');
      expect(d.submit('1'), isFalse);
      expect(d.message, contains('two or more'));
    });

    test('grips stretch ends, move, and set radii', () {
      final a = line(0, 0, 10, 0);
      final g = gripsOf(s.document, a);
      expect(g, hasLength(3));
      s.edit('Stretch', () => g[1].apply(s.document, const Point2(10, 10)));
      near(pt(a, 'end'), const Point2(10, 10));
      s.edit('Stretch', () => gripsOf(s.document, a)[2].apply(s.document, const Point2(15, 15))); // midpoint (5,5)
      near(pt(a, 'start'), const Point2(10, 10));
      final c = s.edit('c', () {
        final id = s.document.createEntity('circle');
        s.document.setNumber(id, 'radius', 10);
        return id;
      });
      final cg = gripsOf(s.document, c);
      expect(cg, hasLength(5));
      s.edit('Stretch', () => cg[1].apply(s.document, const Point2(0, 25)));
      expect(s.document.getNumber(c, 'radius'), closeTo(25, 1e-9));
      // Grips show for a selection, not while a tool runs.
      s.selection = [a, c];
      expect(d.grips, hasLength(8));
      d.submit('l');
      expect(d.grips, isEmpty);
    });

    List<PointW> pts(int id) => s.document.getPoints(id, 'points');

    test('linear, aligned and typed-offset dimensions', () {
      d.submit('dli');
      d.submit('0,0');
      d.submit('30,40');
      // Above the points: horizontal, measuring 30.
      d.aim(const Point2(15, 60));
      expect(d.tool!.preview(const Point2(15, 60)).whereType<PreviewLabel>().single.text, '30');
      d.submit('15,60');
      final h = all('dimension').single;
      expect(s.document.getString(h, 'kind'), 'linear');
      expect(s.document.getNumber(h, 'rotation'), 0);
      expect(s.document.dimensionText(h).text, '30');
      // Beside them: vertical. A typed number is the offset from the points, on the cursor side.
      d.submit('dli');
      d.submit('0,0');
      d.submit('30,40');
      d.aim(const Point2(50, 20));
      d.submit('10');
      final v = all('dimension').last;
      expect(s.document.getNumber(v, 'rotation'), 90);
      expect(pts(v)[2].x, closeTo(40, 1e-9));
      expect(s.document.dimensionText(v).text, '40');
      // The Vertical option overrides the cursor.
      d.submit('dli');
      d.submit('0,0');
      d.submit('30,40');
      expect(d.submit('v'), isTrue);
      d.submit('15,60');
      expect(s.document.getNumber(all('dimension').last, 'rotation'), 90);
      // Aligned, and by picking a line after Enter.
      d.submit('dal');
      d.submit('0,0');
      d.submit('30,40');
      d.submit('-8,6');
      expect(s.document.dimensionText(all('dimension').last).text, '50');
      final ln = s.edit('line', () {
        final id = s.document.createEntity('line');
        s.document.setPoint(id, 'end', const Point2(0, 25.4));
        return id;
      });
      d.submit('dal');
      d.enter();
      expect(d.tool!.picksEntity, isTrue);
      (d.tool as LinearDimTool).pickEntity(ln, const Point2(0, 10));
      d.submit('-5,10');
      s.setUnits('Units', 'in');
      expect(s.document.dimensionText(all('dimension').last).text, '1"');
      expect(all('dimension'), hasLength(5));
      s.undo();
      s.undo();
      expect(all('dimension'), hasLength(4));
    });

    test('angular, radius and diameter dimensions', () {
      int line(Point2 a, Point2 b) => s.edit('line', () {
        final id = s.document.createEntity('line');
        s.document.setPoint(id, 'start', a);
        s.document.setPoint(id, 'end', b);
        return id;
      });
      final a = line(const Point2(0, 0), const Point2(100, 0));
      final b = line(const Point2(10, 10), const Point2(50, 50));
      d.submit('dan');
      final t = d.tool as AngularDimTool;
      t.pickEntity(a, const Point2(80, 0));
      t.pickEntity(b, const Point2(40, 40));
      d.submit('30,10'); // inside the 45° sector
      final ang = all('dimension').single;
      expect(s.document.dimensionText(ang).text, '45°');
      expect(pts(ang)[0].x, closeTo(0, 1e-9)); // the crossing is the vertex
      // By points, on the other side: the reflex angle.
      d.submit('dan');
      d.enter();
      d.submit('0,0');
      d.submit('10,0');
      d.submit('0,10');
      d.submit('-5,-5');
      expect(s.document.dimensionText(all('dimension').last).text, '270°');
      // Parallel lines are refused.
      d.submit('dan');
      (d.tool as AngularDimTool).pickEntity(a, const Point2(10, 0));
      final c = line(const Point2(0, 5), const Point2(10, 5));
      expect(() => (d.tool as AngularDimTool).pickEntity(c, const Point2(5, 5)), throwsStateError);
      d.escape();

      final circle = s.edit('circle', () {
        final id = s.document.createEntity('circle');
        s.document.setPoint(id, 'centre', const Point2(200, 0));
        s.document.setNumber(id, 'radius', 12.5);
        return id;
      });
      d.submit('dra');
      expect(() => (d.tool as RadialDimTool).pickEntity(a, Point2.zero), throwsStateError);
      (d.tool as RadialDimTool).pickEntity(circle, const Point2(212.5, 0));
      d.submit('230,20');
      expect(s.document.dimensionText(all('dimension').last).text, 'R12.5');
      d.submit('ddi');
      (d.tool as RadialDimTool).pickEntity(circle, const Point2(212.5, 0));
      d.submit('200,5');
      final dia = all('dimension').last;
      expect(s.document.dimensionText(dia).text, 'Ø25');
      expect(pts(dia)[0].y, closeTo(-12.5, 1e-9)); // the diameter runs toward the text
    });

    group('dimensions on objects', () {
      AiocadDocument doc() => s.document;
      int line(Point2 a, Point2 b) => s.edit('line', () {
        final id = doc().createEntity('line');
        doc().setPoint(id, 'start', a);
        doc().setPoint(id, 'end', b);
        return id;
      });
      void snapTo(int id, double x, double y, [SnapKind kind = SnapKind.endpoint]) => d.tool!
        ..snap = Snap(Point2(x, y), kind, id)
        ..point(Point2(x, y));

      test('a dimension between snapped ends follows them, and drives them once it has a size', () {
        final a = line(const Point2(0, 0), const Point2(100, 0));
        final b = line(const Point2(0, 50), const Point2(130, 50));
        d.submit('dal');
        snapTo(a, 0, 0);
        snapTo(b, 0, 50);
        d.submit('-10,25');
        final dim = all('dimension').single;
        expect(doc().getAnchors(dim, 'anchors'), [Anchor(a, 'start'), Anchor(b, 'start')]);
        // Now it asks for a size, with the measured one filled in; Enter only measures.
        expect(d.tool, isA<DimSizeTool>());
        expect(d.tool!.initialText, '50');
        expect(d.submit('50'), isTrue);
        expect(d.tool, isNull);
        expect(doc().getBool(dim, 'driving'), isFalse);
        s.edit('move', () => doc().setPoint(b, 'start', const Point2(0, 70)));
        expect(doc().dimensionText(dim).text, '70');

        s.selection = [dim];
        expect(d.selectedDimension, dim);
        d.run(DimSizeTool(host, dim));
        expect(d.submit('60'), isTrue, reason: d.message);
        expect(doc().getBool(dim, 'driving'), isTrue);
        final p = doc().getPoint(a, 'start'), q = doc().getPoint(b, 'start');
        expect(math.sqrt(math.pow(p.x - q.x, 2) + math.pow(p.y - q.y, 2)), closeTo(60, 1e-6));
        // An expression keeps following its variable.
        s.edit('variable', () {
          final v = doc().createEntity('variable', name: 'gap');
          doc().setString(v, 'expression', '40mm');
        });
        d.run(DimSizeTool(host, dim));
        expect(d.submit('gap * 2'), isTrue, reason: d.message);
        expect(doc().getNumber(dim, 'length'), closeTo(80, 1e-9));
        d.run(DimSizeTool(host, dim));
        expect(d.tool!.initialText, 'gap * 2');
        // A word that is no variable starts its command; nonsense stays to be corrected.
        expect(d.submit('gap *'), isFalse);
        expect(d.tool, isA<DimSizeTool>());
        expect(d.submit('l'), isTrue);
        expect(d.tool, isA<LineTool>());
        d.escape();
        d.run(DimSizeTool(host, dim));
        expect(d.submit('Reference'), isTrue);
        expect(doc().getBool(dim, 'driving'), isFalse);
        expect(doc().getExpression(dim, 'length'), '');
      });

      test('typed points and middles of polyline segments stay unattached', () {
        final pl = s.edit('polyline', () {
          final id = doc().createEntity('polyline');
          doc().setPoints(id, 'vertices', const [PointW(0, 0), PointW(10, 0), PointW(10, 10)]);
          return id;
        });
        expect(anchorOf(doc(), Snap(const Point2(5, 0), SnapKind.midpoint, pl)), isNull);
        expect(anchorOf(doc(), Snap(const Point2(10, 0), SnapKind.endpoint, pl)), Anchor(pl, 'v1'));
        d.submit('dal');
        snapTo(pl, 0, 0);
        d.submit('10,0');
        d.submit('5,5');
        expect(d.tool, isNull);
        expect(doc().getAnchors(all('dimension').single, 'anchors'), isEmpty);
        // A constraint needs objects.
        d.submit('dcaligned');
        expect(d.submit('0,0'), isFalse);
        expect(d.message, contains('objects'));
        // A straight segment is as good as a line.
        d.enter();
        (d.tool as LinearDimTool).pickEntity(pl, const Point2(10, 6));
        expect(d.submit('20,5'), isTrue, reason: d.message);
        expect(doc().getAnchors(all('dimension').last, 'anchors'), [Anchor(pl, 's1')]);
        expect(d.submit('25'), isTrue, reason: d.message);
        final v = doc().getPoints(pl, 'vertices');
        expect(math.sqrt(math.pow(v[2].x - v[1].x, 2) + math.pow(v[2].y - v[1].y, 2)), closeTo(25, 1e-6));
      });

      test('a size the drawing already keeps can be added as a measurement', () {
        final a = line(const Point2(0, 0), const Point2(100, 0));
        void add() {
          d.submit('dca');
          d.enter();
          (d.tool as LinearDimTool).pickEntity(a, const Point2(50, 0));
        }

        add();
        expect(d.submit('50,20'), isTrue, reason: d.message);
        expect(d.tool!.focus, isTrue);
        d.enter();
        expect(doc().getBool(all('dimension').single, 'driving'), isTrue);
        add();
        expect(d.submit('50,30'), isFalse);
        expect(d.refusedBy, {all('dimension').single});
        expect(d.tool!.options.map((o) => o.keyword), ['Horizontal', 'Vertical', 'Reference'].skip(2));
        expect(d.submit('Reference'), isTrue);
        expect(all('dimension'), hasLength(2));
        expect(doc().getBool(all('dimension').last, 'driving'), isFalse);
      });

      test('the dimensions that fit a selection', () {
        final a = line(const Point2(0, 0), const Point2(100, 0));
        final b = line(const Point2(0, 50), const Point2(100, 50));
        final c = line(const Point2(0, 0), const Point2(0, 80));
        final k = s.edit('circle', () {
          final id = doc().createEntity('circle');
          doc().setPoint(id, 'centre', const Point2(200, 30));
          doc().setNumber(id, 'radius', 10);
          return id;
        });
        List<String> kinds(List<int> ids) => [for (final o in dimensionOffers(doc(), ids)) o.kind];
        expect(kinds([a]), ['length']);
        expect(kinds([k]), ['radius', 'diameter']);
        expect(kinds([a, b]), ['distance']);
        expect(kinds([a, c]), ['angle']);
        expect(kinds([a, k]), ['distance']);
        expect(kinds([a, b, c]), isEmpty);
        void add(List<int> ids, String at, String size) {
          d.run(dimensionOffers(doc(), ids).first.tool(host));
          expect(d.submit(at), isTrue, reason: d.message);
          expect(d.submit(size), isTrue, reason: d.message);
          expect(doc().getBool(all('dimension').last, 'driving'), isTrue);
        }

        add([k], '230,40', '15');
        expect(doc().getNumber(k, 'radius'), closeTo(15, 1e-9));
        add([a, k], '150,10', '45');
        // Between lines: from the ends nearest to where it is placed, on either side.
        final e = line(const Point2(0, 300), const Point2(100, 300));
        final f = line(const Point2(0, 350), const Point2(100, 350));
        d.run(dimensionOffers(doc(), [e, f]).single.tool(host));
        expect((d.tool!.preview(const Point2(130, 325)).first as PreviewLine).a, const Point2(100, 300));
        expect((d.tool!.preview(const Point2(-20, 325)).first as PreviewLine).a, const Point2(0, 300));
        d.submit('130,325');
        expect(doc().getAnchors(all('dimension').last, 'anchors'), [Anchor(e, 'end'), Anchor(f)]);
        d.submit('40');
        expect(doc().getPoint(f, 'end').y - doc().getPoint(e, 'end').y, closeTo(40, 1e-6));
        add([a, c], '10,10', '60');
        expect(doc().dimensionText(all('dimension').last).text, '60°');
      });
    });

    test('fillet rounds a corner of a polyline, offset can come apart', () {
      final doc = s.document;
      final id = s.edit('rooms', () {
        final id = doc.createEntity('polyline');
        const xy = [
          [0.0, 0.0], [50.0, 0.0], [50.0, 20.0], [100.0, 20.0], [100.0, 0.0], [150.0, 0.0], //
          [150.0, 50.0], [100.0, 50.0], [100.0, 30.0], [50.0, 30.0], [50.0, 50.0], [0.0, 50.0],
        ];
        doc.setPoints(id, 'vertices', [for (final [x, y] in xy) PointW(x, y)]);
        doc.setBool(id, 'closed', true);
        return id;
      });
      OffsetTool.lastDistance = 6;
      d.start(DraftToolKind.offset);
      final o = d.tool! as OffsetTool;
      o.enter(); // the last distance
      o.pickEntity(id, const Point2(25, 0));
      o.point(const Point2(25, 25));
      expect(doc.list('polyline'), hasLength(3));
      s.undo();
      expect(doc.list('polyline'), [id]);

      FilletTool.radius = 8;
      d.start(DraftToolKind.fillet);
      final f = d.tool! as FilletTool;
      f.pickEntity(id, const Point2(25, 0));
      f.pickEntity(id, const Point2(0, 25));
      expect(doc.getPoints(id, 'vertices'), hasLength(13));
      expect(doc.list('arc'), isEmpty);

      // The other corners at once: the ones without room for it stay, and it says so.
      FilletTool.radius = 12;
      d.start(DraftToolKind.fillet);
      expect(d.tool!.option('all'), isTrue);
      expect(d.tool!.prompt, contains('all of its corners (radius 12)'));
      (d.tool! as FilletTool).pickEntity(id, const Point2(25, 0));
      expect(d.message, contains('too large for 4 corners'));
      expect(d.tool, isNull);
      expect(doc.getPoints(id, 'vertices'), hasLength(20));
      s.undo();
      expect(doc.getPoints(id, 'vertices'), hasLength(13));
      FilletTool.radius = 0;
      d.start(DraftToolKind.fillet);
      d.tool!.option('all');
      expect(d.tool!.prompt, contains('radius:'));
      FilletTool.radius = 0;
    });

    group('auto constraints', () {
      late AiocadDocument doc;
      setUp(() {
        doc = s.document;
        d.toggle(auto: true, ortho: true);
      });
      List<String> rules() => [
        for (final id in doc.list('constraint'))
          '${doc.getString(id, 'kind')} ${doc.getAnchors(id, 'anchors').join(' ')}',
      ];
      void click(double x, double y) {
        final at = d.viewport.view2d.value.worldToScreen(Point2(x, y));
        d.click(at);
      }

      test('lines keep their joints and directions', () {
        d.start(DraftToolKind.line);
        click(0, 0);
        click(100, 3); // ortho: (100, 0)
        click(98, 60); // (100, 60)
        d.submit('Close');
        final [a, b, c] = doc.list('line');
        expect(doc.getPoint(a, 'end').x, closeTo(100, 1e-9));
        expect(rules(), [
          'horizontal $a',
          'coincident $b:start $a:end',
          'vertical $b',
          'coincident $c:start $b:end',
          'coincident $c:end $a:start',
        ]);
        // Undoing a segment takes its constraints with it.
        doc.undo();
        expect(rules(), hasLength(3));
      });

      test('a rectangle stays one; typed input has no directions to keep', () {
        d.submit('rec');
        d.submit('0,0');
        d.submit('80,50');
        final r = doc.list('polyline').single;
        expect(rules(), ['horizontal $r:s0', 'horizontal $r:s2', 'vertical $r:s1', 'vertical $r:s3']);
        d.submit('l');
        d.submit('200,0');
        d.submit('250,0');
        d.escape();
        expect(rules(), hasLength(4));
        d.toggle(auto: false);
        d.submit('rec');
        d.submit('300,0');
        d.submit('380,50');
        expect(rules(), hasLength(4));
      });

      test('snapped points stay on what they were snapped to', () {
        final line = s.edit('line', () {
          final id = doc.createEntity('line');
          doc.setPoint(id, 'end', const Point2(100, 0));
          return id;
        });
        Snap end() => Snap(const Point2(100, 0), SnapKind.endpoint, line);
        void at(DraftTool t, Point2 p, [Snap? snap]) {
          t
            ..auto = true
            ..tracked = false
            ..snap = snap;
          t.point(p);
        }

        final circle = CircleTool(host);
        at(circle, const Point2(100, 0), end());
        at(circle, const Point2(100, 30));
        final c = doc.list('circle').single;
        final arc = ArcTool(host);
        // Clockwise, so the arc's own start is where it was drawn to.
        at(arc, const Point2(0, 0), Snap(const Point2(0, 0), SnapKind.endpoint, line));
        at(arc, const Point2(20, 20));
        at(arc, const Point2(40, 0), Snap(const Point2(40, 0), SnapKind.nearest, line));
        final a = doc.list('arc').single;
        final p = PointTool(host);
        at(p, const Point2(50, 0), Snap(const Point2(50, 0), SnapKind.midpoint, line));
        final pt = doc.list('point').single;
        expect(rules(), [
          'coincident $c:centre $line:end',
          'coincident $a:end $line:start',
          'point_on_curve $a:start $line',
          'coincident $pt $line:mid',
        ]);
      });
    });

    test('constrain automatically, after a review', () async {
      final doc = s.document;
      final ids = s.edit('draw', () {
        int line(Point2 a, Point2 b) {
          final id = doc.createEntity('line');
          doc.setPoint(id, 'start', a);
          doc.setPoint(id, 'end', b);
          return id;
        }

        return [
          line(const Point2(0, 0), const Point2(100, 0.4)),
          line(const Point2(100.2, 0), const Point2(100, 60)),
        ];
      });
      s.selection = ids;
      host.review = (found) => null; // cancelled
      d.submit('autoconstrain');
      await (d.tool! as AutoConstrainTool).pending;
      expect(d.tool, isNull);
      expect(doc.list('constraint'), isEmpty);
      host.review = (found) => found;
      d.submit('gcauto');
      await (d.tool! as AutoConstrainTool).pending;
      expect(d.message, isNull);
      expect([for (final id in doc.list('constraint')) doc.getString(id, 'kind')], [
        'coincident',
        'horizontal',
        'vertical',
      ]);
      expect(doc.getPoint(ids[0], 'start').y, closeTo(doc.getPoint(ids[0], 'end').y, 1e-6));
      doc.undo(); // one step
      expect(doc.list('constraint'), isEmpty);
    });

    test('paste: by the lower left corner, in the original place, and what is left out', () {
      final doc = s.document;
      final from = AiocadDocument.create(AiocadCore.instance!);
      addTearDown(from.dispose);
      late int circle, wall;
      from.edit('Draw', () {
        circle = from.createEntity('circle');
        from.setPoint(circle, 'centre', const Point2(100, 100));
        from.setNumber(circle, 'radius', 10);
        wall = from.createEntity('wall');
      });
      final clip = from.copy([circle]).clip;
      addTearDown(clip.dispose);
      d.run(PasteTool(host, clip));
      expect(d.tool!.preview(const Point2(0, 0)).single, isA<PreviewPolyline>());
      d.submit('0,0');
      expect(d.tool, isNull);
      final first = doc.list('circle').single;
      expect(s.selection, [first]);
      expect(doc.getPoint(first, 'centre').x, closeTo(10, 0.01));
      d.run(PasteTool(host, clip));
      d.submit('original');
      expect(doc.getPoint(doc.list('circle').last, 'centre'), const Point2(100, 100));
      s.undo();
      expect(doc.list('circle'), [first]);

      // A sheet takes the circle and not the wall, and says so.
      final both = from.copy([circle, wall]).clip;
      addTearDown(both.dispose);
      final sheet = s.edit('sheet', () => doc.createEntity('sheet'));
      s.sheet = sheet;
      d.run(PasteTool(host, both));
      d.submit('0,0');
      expect(d.message, host.strings.pasteLeft(1));
      expect(doc.listIn('circle', sheet), hasLength(1));
      expect(doc.list('wall'), isEmpty);
      s.sheet = 0;
      d.run(PasteTool(host, both));
      d.escape();
      expect(doc.list('wall'), isEmpty);
    });

    test('explode, and corners added and removed', () {
      final doc = s.document;
      final p = s.edit('draw', () {
        final id = doc.createEntity('polyline');
        doc.setPoints(id, 'vertices', const [PointW(0, 0), PointW(50, 0), PointW(50, 30)]);
        return id;
      });
      d.submit('av');
      (d.tool! as VertexTool).pickEntity(p, const Point2(20, 1));
      expect(doc.getPoints(p, 'vertices'), hasLength(4));
      expect(doc.getPoints(p, 'vertices')[1].x, closeTo(20, 1e-9));
      d.submit('rv');
      (d.tool! as VertexTool).pickEntity(p, const Point2(49, 2));
      expect([for (final v in doc.getPoints(p, 'vertices')) v.x], [0, 20, 50]);
      d.escape();
      s.selection = [p];
      d.submit('x');
      expect(d.tool, isNull);
      expect(s.selection, doc.list('line'));
      expect(doc.list('line'), hasLength(2));
      d.submit('explode');
      expect(d.message, contains('polylines'));
    });

    test('dragging a constrained line takes its neighbours along', () async {
      final doc = s.document;
      final ids = <int>[];
      doc.edit('Draw', () {
        for (final (a, b) in const [
          (Point2(0, 0), Point2(100, 0)),
          (Point2(100, 0), Point2(100, 60)),
        ]) {
          ids.add(doc.createEntity('line'));
          doc.setPoint(ids.last, 'start', a);
          doc.setPoint(ids.last, 'end', b);
        }
        void rule(String kind, List<Anchor> anchors) {
          final id = doc.createEntity('constraint');
          doc.setString(id, 'kind', kind);
          doc.setAnchors(id, 'anchors', anchors);
        }

        rule('horizontal', [Anchor(ids[0])]);
        rule('vertical', [Anchor(ids[1])]);
        rule('coincident', [Anchor(ids[0], 'end'), Anchor(ids[1], 'start')]);
      });
      final view = d.viewport.view2d.value;
      s.selection = [ids[0]];
      expect(d.beginDrag(view.worldToScreen(const Point2(100, 0))), isTrue);
      expect(d.ruleDrag, isNotNull);
      for (var i = 1; i <= 10; i++) {
        d.dragTo(view.worldToScreen(Point2(100.0 + 4 * i, 2.0 * i)));
      }
      await d.ruleDrag!.settled;
      expect(d.ruleDrag!.outline, hasLength(2)); // both lines
      expect(doc.getPoint(ids[1], 'end').x, 100); // nothing is written yet
      expect(d.endDrag(view.worldToScreen(const Point2(150, 30))), isTrue);
      while (d.ruleDrag != null) {
        await Future<void>.delayed(const Duration(milliseconds: 1));
      }
      expect(d.message, isNull);
      expect(doc.getPoint(ids[0], 'end').x, closeTo(150, 1e-6));
      expect(doc.getPoint(ids[0], 'start').y, closeTo(30, 1e-6));
      expect(doc.getPoint(ids[1], 'end').x, closeTo(150, 1e-6));
      doc.undo(); // one step
      expect(doc.getPoint(ids[0], 'end'), const Point2(100, 0));

      // Held in place: it says so and nothing changes.
      doc.edit('Fix', () {
        for (final id in ids) {
          final r = doc.createEntity('constraint');
          doc.setString(r, 'kind', 'fixed');
          doc.setAnchors(r, 'anchors', [Anchor(id)]);
        }
      });
      final revision = doc.revision;
      d.beginDrag(view.worldToScreen(const Point2(100, 0)));
      d.endDrag(view.worldToScreen(const Point2(150, 30)));
      while (d.ruleDrag != null) {
        await Future<void>.delayed(const Duration(milliseconds: 1));
      }
      expect(d.message, contains('constraints hold it'));
      expect(doc.revision, revision);

      // Esc drops it.
      d.beginDrag(view.worldToScreen(const Point2(100, 0)));
      d.dragTo(view.worldToScreen(const Point2(150, 30)));
      d.escape();
      expect(d.ruleDrag, isNull);
      expect(doc.revision, revision);
    });

    test('constraint tools pick parts: ends, polyline segments, arcs', () {
      final doc = s.document;
      late int ln, pl, circle;
      s.edit('draw', () {
        ln = doc.createEntity('line');
        doc.setPoint(ln, 'start', const Point2(0, 0));
        doc.setPoint(ln, 'end', const Point2(100, 5));
        pl = doc.createEntity('polyline');
        // Along the top, then a half circle to the right of the way down.
        doc.setPoints(pl, 'vertices', const [PointW(0, 50), PointW(80, 60, -1), PointW(80, 20)]);
        circle = doc.createEntity('circle');
        doc.setPoint(circle, 'centre', const Point2(200, 0));
        doc.setNumber(circle, 'radius', 10);
      });
      void pick(int id, double x, double y) => (d.tool as RuleTool).pickEntity(id, Point2(x, y));
      List<Anchor> last() => doc.getAnchors(all('constraint').last, 'anchors');

      expect(d.submit('gcpar'), isTrue);
      expect(d.tool!.prompt, 'Pick a line:');
      expect(() => pick(circle, 200, 0), throwsStateError);
      pick(ln, 50, 0);
      expect(d.tool!.prompt, 'Pick the second line:');
      expect(() => pick(ln, 10, 0), throwsStateError); // the same one
      expect(() => pick(pl, 100, 40), throwsStateError); // the arc
      d.tool!.hovered = pl;
      expect(d.tool!.preview(const Point2(40, 55)), hasLength(2)); // both lines light up
      pick(pl, 40, 55);
      expect(d.tool!.done, isTrue);
      expect(last(), [Anchor(ln), Anchor(pl, 's0')]);
      final v = doc.getPoints(pl, 'vertices'), a = doc.getPoint(ln, 'start'), b = doc.getPoint(ln, 'end');
      expect((v[1].x - v[0].x) * (b.y - a.y) - (v[1].y - v[0].y) * (b.x - a.x), closeTo(0, 1e-6));

      d.submit('gceq');
      pick(pl, 100, 40);
      pick(circle, 210, 0);
      expect(last(), [Anchor(pl, 's1'), Anchor(circle)]);
      final arc = circleAnchorAt(doc, pl, const Point2(100, 40))!;
      expect(arc.radius, closeTo(doc.getNumber(circle, 'radius'), 1e-6));

      d.submit('gcc');
      pick(ln, 90, 5);
      pick(circle, 200, 0);
      expect(last(), [Anchor(ln, 'end'), Anchor(circle, 'centre')]);
      expect(doc.getPoint(ln, 'end').x, closeTo(doc.getPoint(circle, 'centre').x, 1e-6));

      // Two points instead of a line; what the drawing keeps already is refused.
      d.submit('gch');
      d.submit('Points');
      d.tool!.hovered = ln;
      expect(d.tool!.preview(const Point2(0, 0)).single, isA<PreviewMark>()); // where it would pick
      pick(ln, 0, 0);
      expect(d.tool!.preview(const Point2(0, 0)).single, isA<PreviewMark>());
      pick(circle, 200, 0);
      expect(last(), [Anchor(ln, 'start'), Anchor(circle, 'centre')]);
      final n = all('constraint').length;
      d.submit('gch');
      expect(() => pick(ln, 50, 0), throwsA(isA<AiocadCoreException>()));
      expect(all('constraint'), hasLength(n));
      d.escape();
      d.submit('gcfix');
      d.submit('Object');
      pick(ln, 50, 0);
      expect(last(), [Anchor(ln)]);
      // With objects selected, a command adds its constraint at once.
      final other = s.edit('line', () {
        final id = doc.createEntity('line');
        doc.setPoint(id, 'start', const Point2(0, -50));
        doc.setPoint(id, 'end', const Point2(40, -90));
        return id;
      });
      s.selection = [ln, other];
      d.submit('gcperp');
      expect(d.tool, isNull);
      expect(doc.getString(all('constraint').last, 'kind'), 'perpendicular');
      expect(toolAliases.values.toSet(), containsAll(ruleOfTool.keys));
    });

    test('measure distance, angle, area by points and by object', () {
      d.submit('mea');
      final m = d.tool as MeasureTool;
      d.submit('0,0');
      d.submit('30,40');
      expect(m.info, 'Distance = 50 mm, ΔX = 30, ΔY = 40, angle 53.1301°');
      expect(d.tool, same(m)); // it repeats
      expect(d.submit('a'), isTrue);
      d.submit('0,0');
      d.submit('10,0');
      d.submit('0,-10');
      expect(m.info, 'Angle = 90°');
      expect(d.submit('ar'), isTrue);
      expect(m.mode, MeasureMode.area);
      for (final p in ['0,0', '100,0', '100,50', '0,50']) {
        d.submit(p);
      }
      d.enter();
      expect(m.info, 'Area = 5000 mm², perimeter = 300 mm');
      expect(d.submit('o'), isTrue);
      expect(m.picksEntity, isTrue);
      final pl = s.edit('pl', () {
        final id = s.document.createEntity('polyline');
        // A 20 × 10 slot: two straight sides and two half circles.
        s.document.setPoints(id, 'vertices', const [PointW(0, 0), PointW(20, 0, 1), PointW(20, 10), PointW(0, 10, 1)]);
        s.document.setBool(id, 'closed', true);
        return id;
      });
      m.pickEntity(pl, Point2.zero);
      final area = 20 * 10 + math.pi * 25;
      final perimeter = 40 + 2 * math.pi * 5;
      expect(m.info, 'Area = ${area.toStringAsFixed(2)} mm², perimeter = ${perimeter.toStringAsFixed(3)} mm');
      s.setUnits('Units', 'm');
      d.submit('d');
      d.submit('0,0');
      d.submit('1.5,2');
      expect(m.info, startsWith('Distance = 2.5 m'));
      expect(s.document.canUndo, isTrue);
      d.escape();
      expect(d.tool, isNull);
    });

    test('Hatch: picks inside areas with islands, the pattern option, closed objects', () async {
      d.submit('rec');
      d.submit('0,0');
      d.submit('@100,100');
      d.submit('c');
      d.submit('50,50');
      d.submit('20');
      final circle = all('circle').single;
      s.selection = const [];
      expect(d.submit('h'), isTrue);
      expect(d.tool, isA<HatchTool>());
      expect(d.tool!.snaps, isFalse);
      expect(d.submit('10,10'), isTrue);
      final ring = all('hatch').single;
      expect(s.document.getNumbers(ring, 'loops'), hasLength(2)); // the circle is an island
      expect(s.document.getString(ring, 'pattern'), 'SOLID');
      // Nothing closed out there: a message, no hatch, and the tool goes on.
      d.submit('500,500');
      expect(d.message, host.strings.draftNoClosedArea);
      expect(all('hatch'), hasLength(1));
      // Pattern, then a pick inside the circle.
      host.nextFill = const HatchFill(pattern: 'BRICK', scale: 2, angle: 30);
      expect(d.submit('p'), isTrue);
      await (d.tool as HatchTool).pending;
      d.submit('50,50');
      final inner = all('hatch').last;
      expect(s.document.getString(inner, 'pattern'), 'BRICK');
      expect(s.document.getNumber(inner, 'scale'), 2);
      expect(s.document.getNumber(inner, 'angle'), 30);
      expect(s.document.getNumbers(inner, 'loops'), hasLength(1));
      d.enter();
      expect(d.tool, isNull);
      // Each hatch was one undo step.
      s.undo();
      expect(all('hatch'), [ring]);
      // A selected closed shape is hatched at once, with the last fill.
      s.selection = [circle];
      d.start(DraftToolKind.hatch);
      expect(d.tool, isNull);
      final byObject = all('hatch').last;
      expect(byObject, isNot(ring));
      expect(s.document.getPoints(byObject, 'vertices'), hasLength(2)); // the circle, exactly
      expect(s.selection, [byObject]);
      // Objects: a line isn't closed.
      s.selection = const [];
      d.submit('line');
      d.submit('200,0');
      d.submit('300,0');
      d.enter();
      d.submit('h');
      d.submit('o');
      expect(d.tool!.selecting, isTrue);
      s.selection = [all('line').single];
      d.enter();
      expect(d.message, contains('closed'));
      HatchTool.fill = const HatchFill();
    });

    test('pattern lines follow a scale and angle change', () {
      // One family: 45°, base (10, 0), offset (0, 5), dashes 3 and -1.
      final moved = placePatternLines(const [45, 10, 0, 0, 5, 2, 3, -1], 2, 90);
      expect(moved[0], 135);
      expect(moved[1], closeTo(0, 1e-12));
      expect(moved[2], closeTo(20, 1e-12));
      expect(moved[3], closeTo(-10, 1e-12));
      expect(moved[4], closeTo(0, 1e-12));
      expect(moved.sublist(5), [2, 6, -2]);
      expect(AiocadCore.instance!.hatchPatterns().map((p) => p.name), containsAll(['ANSI31', 'BRICK', 'CONCRETE']));
    });

    test('the library: every item drawn inside its box, on a known layer', () {
      final lib = Library.parse(File('assets/library/library.json').readAsStringSync());
      final ids = lib.items.map((i) => i.id).toList();
      expect(ids.toSet(), hasLength(ids.length));
      for (final id in [
        'bed_double', 'sofa_3', 'dining_4', 'wardrobe', 'counter', 'kitchen_sink', 'wc', 'basin', 'shower', //
        'bathtub', 'floor_trap', 'socket', 'switch', 'light',
      ]) {
        expect(lib.byId(id), isNotNull, reason: id);
      }
      for (final i in lib.items) {
        expect(lib.layerColours, contains(i.layer), reason: i.id);
        expect(i.shapes, isNotEmpty, reason: i.id);
        for (final o in i.shapes.expand((s) => s.outline())) {
          for (final p in o) {
            expect(p.x.abs(), lessThanOrEqualTo(i.width / 2 + 0.5), reason: '${i.id} x $p');
            expect(p.y, inInclusiveRange(-0.5, i.depth + 0.5), reason: '${i.id} y $p');
          }
        }
      }
      expect(lib.items.where((i) => i.isSymbol).map((i) => i.layer).toSet(), containsAll(['P-PLUMB', 'E-POWR']));
      expect(lib.byId('bed_double')!.matches('queen'), isTrue);
      expect(lib.byId('bed_double')!.matches('sofa'), isFalse);
    });

    test('library items go against the wall, reuse their block, and Make block', () async {
      final doc = s.document;
      final lib = Library.parse(File('assets/library/library.json').readAsStringSync());
      final bed = lib.byId('bed_double')!;
      // A 200 mm wall along y = 0 (faces at y = ±100), seen from the room above it.
      s.edit('wall', () {
        final w = doc.createEntity('wall');
        doc.setPoint(w, 'start', const Point2(0, 0));
        doc.setPoint(w, 'end', const Point2(5000, 0));
        doc.setNumber(w, 'thickness', 200);
      });
      final place = PlaceItemTool(host, LibraryPick.item(lib, bed));
      expect(place.snaps, isFalse);
      place.point(const Point2(1500, 900));
      final first = all('insert').single;
      expect(pt(first, 'position'), const Point2(1500, 100)); // on the face
      expect(doc.getNumber(first, 'rotation'), closeTo(0, 1e-9)); // its depth points away from the wall
      final block = doc.getRef(first, 'block').id;
      expect(doc.getString(block, 'source'), 'library:bed_double');
      expect(doc.getNumber(block, 'height'), 500); // shown in 3D
      expect(doc.entityName(block), 'Double bed');
      final layer = doc.getRef(first, 'layer').id;
      expect(doc.entityName(layer), 'A-FURN');
      final parts = [
        for (final t in ['line', 'polyline', 'circle', 'arc'])
          for (final id in all(t))
            if (doc.getRef(id, 'owner').id == block) id,
      ];
      expect(parts, hasLength(bed.shapes.length));
      // From below the wall it faces down; Flip mirrors it; a second one reuses the block.
      place.option('Flip');
      place.point(const Point2(3000, -900));
      final second = all('insert').last;
      expect(pt(second, 'position'), const Point2(3000, -100));
      expect(doc.getNumber(second, 'rotation'), closeTo(180, 1e-9));
      expect(doc.getNumber(second, 'scale_x'), -1);
      expect(doc.getRef(second, 'block').id, block);
      expect(all('block'), hasLength(1));
      expect(all('layer').where((id) => doc.entityName(id) == 'A-FURN'), hasLength(1));
      // Away from walls it goes where clicked, turned by Rotate.
      place.option('Rotate');
      place.point(const Point2(2000, 5000));
      expect(pt(all('insert').last, 'position'), const Point2(2000, 5000));
      expect(doc.getNumber(all('insert').last, 'rotation'), closeTo(90, 1e-9));
      expect(place.preview(const Point2(1500, 900)), hasLength(bed.shapes.length));
      // A free-standing table takes normal snaps.
      expect(PlaceItemTool(host, LibraryPick.item(lib, lib.byId('dining_4')!)).snaps, isTrue);
      s.undo();
      s.undo();
      s.undo();
      expect(all('insert'), isEmpty);
      expect(all('block'), isEmpty); // the block came with the first placement

      // Make block: two lines become block "Chair", replaced by an insert at the base point.
      final a = s.edit('l', () {
        final id = doc.createEntity('line');
        doc.setPoint(id, 'start', const Point2(100, 100));
        doc.setPoint(id, 'end', const Point2(200, 100));
        return id;
      });
      final b = s.edit('l', () {
        final id = doc.createEntity('line');
        doc.setPoint(id, 'start', const Point2(100, 100));
        doc.setPoint(id, 'end', const Point2(100, 200));
        return id;
      });
      s.selection = [a, b];
      host.nextName = 'Chair';
      final make = MakeBlockTool(host);
      expect(make.selecting, isFalse);
      make.point(const Point2(100, 100));
      await make.pending;
      expect(make.done, isTrue);
      final chair = all('block').single;
      expect(doc.entityName(chair), 'Chair');
      expect(doc.getRef(a, 'owner').id, chair);
      expect(pt(a, 'start'), const Point2(0, 0));
      expect(pt(b, 'end'), const Point2(0, 100));
      final ins = all('insert').single;
      expect(s.selection, [ins]);
      expect(pt(ins, 'position'), const Point2(100, 100));
      expect(userBlocks(doc), [chair]);
      expect(blockOutlines(doc, chair), hasLength(2));
      // A taken name is refused, and so are plan objects.
      s.selection = [a];
      final again = MakeBlockTool(host);
      String? message;
      again.onAsync = (m) => message = m;
      again.point(Point2.zero);
      await again.pending;
      expect(message, 'There is already a block called Chair');
      // Constraints can't go into a block: it asks first.
      s.selection = [
        s.edit('constrain', () {
          final id = doc.createEntity('line');
          final c = doc.createEntity('constraint');
          doc.setString(c, 'kind', 'horizontal');
          doc.setAnchors(c, 'anchors', [Anchor(id)]);
          return id;
        }),
      ];
      host
        ..nextName = 'Bench'
        ..loseRules = false;
      await (MakeBlockTool(host)..point(Point2.zero)).pending;
      expect(host.askedLost, 1);
      expect(all('constraint'), hasLength(1));
      expect(all('block'), hasLength(1));
      host.loseRules = true;
      await (MakeBlockTool(host)..point(Point2.zero)).pending;
      expect(all('constraint'), isEmpty);
      expect(all('block'), hasLength(2));
      s.undo();
      s.undo();
      s.selection = [doc.list('wall').single];
      expect(() => MakeBlockTool(host).point(Point2.zero), throwsA(isA<StateError>()));
      s.undo();
      expect(all('block'), isEmpty);
      expect(doc.getRef(a, 'owner').id, 0);
      expect(pt(a, 'start'), const Point2(100, 100));
    });

    test('library and symbols through the command line', () async {
      final lib = Library.parse(File('assets/library/library.json').readAsStringSync());
      host.nextPick = LibraryPick.item(lib, lib.byId('socket')!);
      d.submit('sym');
      expect(d.tool, isA<PickItemTool>());
      await (d.tool! as PickItemTool).picked;
      await Future<void>.delayed(Duration.zero);
      expect(d.tool, isA<PlaceItemTool>());
      expect(d.tool!.name, 'Socket');
      d.submit('0,0');
      expect(all('insert'), hasLength(1));
      expect(s.document.entityName(s.document.getRef(all('insert').single, 'layer').id), 'E-POWR');
      host.nextPick = null;
      d.submit('lib');
      await (d.tool! as PickItemTool).picked;
      await Future<void>.delayed(Duration.zero);
      expect(d.tool, isNull);
    });

    test('site: a 20 ft x 30 ft plot, its setbacks, facing and north', () {
      final doc = s.document;
      s.edit('units', () => doc.setString(AC_ENTITY_DOCUMENT, 'units', 'ft-in'));
      d.submit('plot');
      d.submit('0,0');
      d.submit("@20',30'");
      expect(d.tool, isNull, reason: d.message);
      final plot = plotOf(doc);
      final v = plotVertices(doc, plot);
      expect(v, const [Point2(0, 0), Point2(6096, 0), Point2(6096, 9144), Point2(0, 9144)]);
      // The front (bottom) faces south while north is up; facing west turns north to the left.
      expect(facingOf(v, 90), 'south');
      expect(northFor(v, 'west'), closeTo(180, 1e-9));
      expect(facingOf(v, northFor(v, 'west')), 'west');
      expect(facingOf(v, northFor(v, 'north_east')), 'north_east');
      // One plot per document.
      d.submit('plot');
      expect(d.message, 'The document has a plot: drag its corners, or delete it first');
      expect(d.tool, isNull);

      d.submit('sb');
      expect(d.tool!.prompt, 'Front setback (0"):');
      d.submit("10'");
      expect(d.tool!.prompt, startsWith('Right side setback'));
      d.submit('3\'');
      d.submit('skip');
      d.submit("1'6\"");
      expect(d.tool, isNull);
      expect(doc.getNumbers(plot, 'setbacks'), [closeTo(3048, 1e-9), closeTo(914.4, 1e-9), 0, closeTo(457.2, 1e-9)]);

      d.submit('north');
      d.submit("30',0"); // ft-in: plain numbers are inches
      d.submit('up');
      expect(all('north_arrow'), hasLength(1));
      expect(pt(all('north_arrow').single, 'position'), const Point2(9144, 0));
      expect(doc.getNumber(AC_ENTITY_DOCUMENT, 'north_angle'), 90);
      d.submit('north');
      d.submit('9000,0');
      d.submit('180');
      expect(doc.getNumber(AC_ENTITY_DOCUMENT, 'north_angle'), 180);
      expect(facingOf(v, 180), 'west');
    });

    test('site: a clockwise polygon plot keeps its first edge as the front', () {
      final doc = s.document;
      final tool = PlotTool(host);
      tool.option('Polygon');
      for (final p in const [Point2(0, 0), Point2(0, 1000), Point2(1000, 1000), Point2(1000, 0)]) {
        tool.point(p);
      }
      tool.option('Close');
      expect(tool.done, isTrue);
      final v = plotVertices(doc, plotOf(doc));
      expect({v[0], v[1]}, {const Point2(0, 0), const Point2(0, 1000)});
      expect(frontFacingAngle(v), closeTo(180, 1e-9)); // outward, to the left
      expect(() => SetbacksTool(host), returnsNormally);
      s.undo();
      expect(() => SetbacksTool(host), throwsA(isA<StateError>()));
    });

    test('pictures: placed by two corners, made true to scale, moved, turned, replaced', () async {
      final doc = s.document;
      PickedPicture file(String name) =>
          (name: name, bytes: File('../tests/fixtures/pictures/$name').readAsBytesSync());
      // Cancelled: nothing happens.
      d.submit('im');
      await Future<void>.delayed(Duration.zero);
      expect(d.tool, isNull);
      expect(d.message, isNull);
      // Not a picture: it says so.
      host.nextPicture = (name: 'x', bytes: Uint8List.fromList('nonsense'.codeUnits));
      d.submit('im');
      await Future<void>.delayed(Duration.zero);
      expect(d.tool, isNull);
      expect(d.message, isNotNull);

      host.nextPicture = file('corners.png'); // 48 x 32
      d.submit('im');
      await Future<void>.delayed(Duration.zero);
      expect(d.tool, isA<PictureTool>());
      // The first corner may be any of them: here the upper right one.
      d.submit('4800,3200');
      d.submit('0,1000');
      final id = all('image').single;
      expect(pt(id, 'position'), const Point2(0, 0));
      expect(doc.getNumber(id, 'width'), 4800);
      expect(doc.getNumber(id, 'height'), 3200);
      expect(doc.getNumber(id, 'opacity'), 0.5);
      expect(doc.entityName(doc.getRef(id, 'layer').id), 'Pictures');
      expect(s.selection, [id]);

      // Then its scale: 2400 on it are 12 m.
      expect(d.tool, isA<PictureScaleTool>());
      d.submit('1000,1000');
      d.submit('3400,1000');
      expect(d.tool!.prompt, contains('real distance'));
      d.submit('12000');
      expect(d.tool, isNull);
      expect(doc.getNumber(id, 'width'), closeTo(24000, 1e-6));
      expect(doc.getNumber(id, 'height'), closeTo(16000, 1e-6));
      expect(pt(id, 'position').x, closeTo(-4000, 1e-6)); // about the first point

      // Its grips: middle moves, the far corner scales, the near one turns.
      s.edit('m', () => gripsOf(doc, id)[0].apply(doc, Point2.zero));
      s.edit('s', () => gripsOf(doc, id)[2].apply(doc, const Point2(12000, 8000)));
      expect(doc.getNumber(id, 'width'), closeTo(12000, 1e-6));
      expect(doc.getNumber(id, 'height'), closeTo(8000, 1e-6));
      s.edit('t', () => gripsOf(doc, id)[3].apply(doc, const Point2(0, 5)));
      expect(doc.getNumber(id, 'rotation'), closeTo(90, 1e-9));
      final corners = pictureCorners(doc, id);
      expect(corners[2].x, closeTo(-8000, 1e-6));
      expect(corners[2].y, closeTo(12000, 1e-6));

      // Another file in its place keeps its width.
      final before = doc.getString(id, 'media');
      s.selection = [id];
      host.nextPicture = file('grey.jpg'); // 16 x 16
      d.start(DraftToolKind.pictureReplace);
      await Future<void>.delayed(Duration.zero);
      expect(d.tool, isNull);
      expect(doc.getString(id, 'media'), isNot(before));
      expect(doc.getNumber(id, 'height'), closeTo(12000, 1e-6));
      s.undo();
      expect(doc.getString(id, 'media'), before);

      // By its lower left corner and width; Enter skips the scale.
      d.submit('im');
      await Future<void>.delayed(Duration.zero);
      d.submit('100,200');
      d.submit('500');
      d.enter();
      expect(d.tool, isNull);
      expect(pt(all('image').last, 'position'), const Point2(100, 200));
      expect(doc.getNumber(all('image').last, 'width'), 500);
    });

    test('linked drawings: placed, updated, another file, made our own', () async {
      final doc = s.document;
      var length = 1000.0, stamp = 'a', partial = false;
      LinkedFile read(String path) {
        final other = AiocadDocument.create(AiocadCore.instance!);
        other.edit('l', () => other.setPoint(other.createEntity('line'), 'end', Point2(length, 0)));
        return LinkedFile(name: 'Steel', path: path, stamp: stamp, document: other, partial: partial);
      }

      // Cancelled; then a file that can't be read.
      d.submit('xr');
      await Future<void>.delayed(Duration.zero);
      expect(d.tool, isNull);
      host.nextLink = (_) => throw StateError('no such file');
      d.submit('xr');
      await Future<void>.delayed(Duration.zero);
      expect(d.tool, isNull);
      expect(d.message, 'no such file');

      host.nextLink = (path) => read(path ?? '/jobs/steel.aiocad');
      d.submit('xr');
      await Future<void>.delayed(Duration.zero);
      expect(d.tool!.preview(const Point2(5, 5)), hasLength(1));
      d.enter(); // where it is there
      expect(d.tool, isNull);
      final id = all('insert').single, block = doc.getRef(id, 'block').id;
      expect(s.selection, [id]);
      expect(pt(id, 'position'), Point2.zero);
      expect(doc.entityName(block), 'Steel');
      expect(linkedPath(doc, block), '/jobs/steel.aiocad');
      d.start(DraftToolKind.explode);
      expect(d.message, contains("another file's drawing"));
      expect(all('insert'), [id]);
      d.escape();

      // Nothing new there; then something is.
      s.selection = [id];
      d.start(DraftToolKind.linkUpdate);
      await Future<void>.delayed(Duration.zero);
      expect(d.message, contains('up to date'));
      length = 7000;
      stamp = 'b';
      partial = true;
      s.selection = [id];
      d.start(DraftToolKind.linkUpdate);
      await Future<void>.delayed(Duration.zero);
      expect(d.message, contains('Not everything'));
      expect(doc.getPoint(doc.listIn('line', block).single, 'end').x, 7000);

      // Placed a second time from the library, it is the same one.
      expect(userBlocks(doc), [block]);
      s.edit('own', () => doc.unlink(block));
      expect(linkedPath(doc, block), isNull);
      s.selection = [id];
      d.start(DraftToolKind.linkUpdate);
      expect(d.message, contains('Select a linked drawing'));
    });

    test('stairs: shape, turn, width, place and way; grips move and turn them', () {
      final doc = s.document;
      d.submit('st');
      d.submit('s'); // L
      d.submit('t'); // turning right
      d.submit('1100');
      d.submit('1000,2000');
      d.submit('90');
      final stair = all('stair').single;
      expect(doc.getString(stair, 'kind'), 'l');
      expect(doc.getString(stair, 'turn'), 'right');
      expect(doc.getNumber(stair, 'width'), 1100);
      expect(pt(stair, 'position'), const Point2(1000, 2000));
      expect(doc.getNumber(stair, 'rotation'), 90);
      final info = doc.stairInfo(id: stair);
      expect(info.rises * info.rise, closeTo(info.height, 1e-6));
      // The next one keeps the shape; back to straight, with two clicks.
      d.submit('s');
      d.submit('s');
      expect(d.tool!.options.map((o) => o.keyword), ['Shape']);
      d.submit('5000,0');
      d.submit('5000,-10');
      final second = all('stair').last;
      expect(doc.getString(second, 'kind'), 'straight');
      expect(doc.getNumber(second, 'rotation'), 270);
      d.escape();
      final grips = gripsOf(doc, second);
      s.edit('grip', () => grips[0].apply(doc, const Point2(6000, 0)));
      expect(pt(second, 'position'), const Point2(6000, 0));
      s.edit('grip', () => gripsOf(doc, second)[1].apply(doc, const Point2(9000, 0)));
      expect(doc.getNumber(second, 'rotation'), 0);
    });

    test('beams and slabs, an opening, a roof over the walls', () {
      final doc = s.document;
      d.submit('beam');
      d.submit('d');
      d.submit('600');
      d.submit('0,0');
      d.submit('4000,0');
      d.escape();
      final beam = all('beam').single;
      expect(doc.getNumber(beam, 'depth'), 600);
      expect(doc.getNumber(beam, 'width'), 230);

      d.submit('slab');
      d.submit('0,0');
      d.submit('2000,-1000');
      d.submit('o');
      d.submit('500,500');
      d.submit('900,900');
      d.escape();
      expect([for (final id in all('slab')) doc.getBool(id, 'opening')], [false, true]);

      // No walls yet: Enter has nothing to cover.
      d.submit('roof');
      d.submit('');
      expect(d.message, contains('no walls'));
      d.submit('100'); // no such pitch
      expect(all('roof'), isEmpty);
      d.escape();
      s.edit('walls', () {
        const v = [Point2(0, 0), Point2(8000, 0), Point2(8000, 6000), Point2(0, 6000)];
        for (var i = 0; i < 4; i++) {
          final w = doc.createEntity('wall');
          doc.setPoint(w, 'start', v[i]);
          doc.setPoint(w, 'end', v[(i + 1) % 4]);
        }
      });
      d.submit('roof');
      d.submit('35');
      d.submit('');
      final roof = all('roof').single;
      expect(doc.getNumber(roof, 'pitch'), 35);
      expect(doc.getPoints(roof, 'vertices'), isEmpty);
      expect(s.selected, roof);
      final hip = doc.roofInfo(roof);
      expect(hip.problem, isEmpty);
      expect(hip.walls, hasLength(1));
      expect(hip.top, greaterThan(hip.base + 1500));
    });

    test('gables are chosen by their edges', () {
      final doc = s.document;
      expect(() => GableTool(host), throwsA(isA<StateError>()));
      d.submit('roof');
      d.submit('0,0');
      d.submit('8000,6000');
      final roof = all('roof').single;
      d.submit('gable');
      d.submit('8100,3000');
      d.submit('-100,3000');
      expect(doc.getString(roof, 'kind'), 'gable');
      expect(doc.getNumbers(roof, 'gables'), [1, 3]);
      expect(doc.roofInfo(roof).problem, isEmpty);
      d.submit('8100,3000');
      d.submit('-100,3000');
      expect(doc.getString(roof, 'kind'), 'hip');
      expect(doc.getNumbers(roof, 'gables'), isEmpty);
    });

    test('building tools draw on the floor that shows', () {
      final doc = s.document;
      late int first;
      s.edit('floor', () => first = doc.addFloor('First floor'));
      s.floor = first;
      d.submit('beam');
      d.submit('0,0');
      d.submit('3000,0');
      d.escape();
      expect(doc.listIn('beam', first), hasLength(1));
      expect(doc.listIn('beam', 0), isEmpty);
    });

    test('auto dimensions switch on and off, one undo step', () {
      final doc = s.document;
      expect(doc.getBool(AC_ENTITY_DOCUMENT, 'auto_dimensions'), isTrue);
      d.submit('ad');
      expect(d.tool, isNull);
      expect(doc.getBool(AC_ENTITY_DOCUMENT, 'auto_dimensions'), isFalse);
      expect(doc.undoLabel, 'Hide auto dimensions');
      d.submit('ad');
      expect(doc.getBool(AC_ENTITY_DOCUMENT, 'auto_dimensions'), isTrue);
      s.undo();
      expect(doc.getBool(AC_ENTITY_DOCUMENT, 'auto_dimensions'), isFalse);
    });
  });
}
