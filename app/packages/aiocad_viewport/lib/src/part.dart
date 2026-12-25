// SPDX-License-Identifier: GPL-3.0-or-later
// Parts (M5, ADR-021): the steps that make them, the state of their solids, and what a point of
// the 3D view hits.
import 'dart:convert';
import 'dart:math' as math;
import 'dart:ffi';
import 'dart:ui' show Offset;

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';
import 'document.dart';
import 'job.dart';

/// Types of steps, in the order they are offered.
const stepTypes = [
  'sketch', 'extrude', 'revolve', 'hole', 'sweep', 'loft', 'fillet', 'chamfer', 'shell', 'draft', 'pattern', //
  'mirror', 'combine', 'imported',
];

/// Steps whose work a pattern or a mirror can repeat.
const repeatableTypes = ['extrude', 'revolve', 'hole', 'sweep', 'loft'];

/// A point in space, mm.
typedef Point3 = ({double x, double y, double z});

Point3 _point3(Object? j) {
  final v = (j! as List).cast<num>();
  return (x: v[0].toDouble(), y: v[1].toDouble(), z: v[2].toDouble());
}

/// How a step's last build went. [waiting]: it is after the rollback bar.
enum StepStatus { built, failed, suppressed, waiting }

final class PartStep {
  const PartStep({
    required this.id,
    required this.type,
    required this.body,
    required this.status,
    this.message = '',
    this.property = '',
    this.bad = const [],
  });

  final int id;
  final String type;

  /// The body it works on (0 for sketches).
  final int body;
  final StepStatus status;

  /// Why it failed.
  final String message;

  /// The property whose reference is missing, and the indexes of its missing items.
  final String property;
  final List<int> bad;
}

/// Where a part of an assembly is: its origin, and how it is turned (a unit quaternion).
final class Placement {
  const Placement([this.at = (x: 0, y: 0, z: 0), this.turn = const (x: 0, y: 0, z: 0, w: 1)]);

  /// From the property `place` of an instance.
  factory Placement.of(List<double> v) =>
      Placement((x: v[0], y: v[1], z: v[2]), (x: v[3], y: v[4], z: v[5], w: v[6]));

  /// Turned by angles (degrees) about X, then Y, then Z, all fixed in space.
  factory Placement.turned(Point3 at, Point3 angles) {
    ({double x, double y, double z, double w}) half(double degrees, int axis) {
      final a = degrees * math.pi / 360, s = math.sin(a);
      return (x: axis == 0 ? s : 0, y: axis == 1 ? s : 0, z: axis == 2 ? s : 0, w: math.cos(a));
    }

    return Placement(at, _times(half(angles.z, 2), _times(half(angles.y, 1), half(angles.x, 0))));
  }

  final Point3 at;
  final ({double x, double y, double z, double w}) turn;

  static ({double x, double y, double z, double w}) _times(
          ({double x, double y, double z, double w}) a, ({double x, double y, double z, double w}) b) =>
      (
        x: a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        y: a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        z: a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        w: a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
      );

  /// The angles that [Placement.turned] takes for this turn, within -180 to 180.
  Point3 get angles {
    final (:x, :y, :z, :w) = turn;
    const degrees = 180 / math.pi;
    final sinY = (2 * (w * y - z * x)).clamp(-1.0, 1.0);
    if (sinY.abs() > 1 - 1e-12) {
      // Looking along X: only the sum or the difference of the other two counts.
      return (x: 0, y: sinY.sign * 90, z: math.atan2(2 * (w * z - x * y), 1 - 2 * (x * x + z * z)) * degrees);
    }
    return (
      x: math.atan2(2 * (w * x + y * z), 1 - 2 * (x * x + y * y)) * degrees,
      y: math.asin(sinY) * degrees,
      z: math.atan2(2 * (w * z + x * y), 1 - 2 * (y * y + z * z)) * degrees,
    );
  }

  List<double> get numbers => [at.x, at.y, at.z, turn.x, turn.y, turn.z, turn.w];
}

/// An assembly as last put together.
final class AssemblyState {
  const AssemblyState({this.places = const {}, this.freedom = const {}, this.problems = const {}});

  /// Where its parts are, by instance.
  final Map<int, Placement> places;

  /// In how many ways each of them can still move: 0 to 6.
  final Map<int, int> freedom;

  /// Why mates that don't hold don't.
  final Map<int, String> problems;
}

/// The solids of a document as last built.
final class PartState {
  const PartState({
    this.revision = 0,
    this.steps = const [],
    this.bodies = const {},
    this.triangles = 0,
    this.lost = const {},
    this.viewProblems = const {},
    this.meshProblems = const {},
    this.box,
    this.sectionProblem = '',
    this.assemblies = const {},
  });

  factory PartState.fromJson(String text) {
    final j = jsonDecode(text) as Map<String, dynamic>;
    return PartState(
      revision: j['revision'] as int,
      steps: [
        for (final s in (j['steps'] as List).cast<Map<String, dynamic>>())
          PartStep(
            id: s['id'] as int,
            type: s['type'] as String,
            body: s['body'] as int,
            status: StepStatus.values.byName(s['status'] as String),
            message: s['message'] as String,
            property: s['property'] as String,
            bad: (s['bad'] as List).cast<int>(),
          ),
      ],
      bodies: (j['bodies'] as List).cast<int>().toSet(),
      triangles: j['triangles'] as int,
      lost: (j['lost'] as List).cast<int>().toSet(),
      meshProblems: {
        for (final m in (j['meshes'] as List).cast<Map<String, dynamic>>())
          if (m['message'] != '') m['id'] as int: m['message'] as String,
      },
      box: switch ((j['box'] as List).cast<num>()) {
        [final a, final b, final c, final d, final e, final f] => (
          (x: a.toDouble(), y: b.toDouble(), z: c.toDouble()),
          (x: d.toDouble(), y: e.toDouble(), z: f.toDouble()),
        ),
        _ => null,
      },
      sectionProblem: j['section'] as String,
      assemblies: {
        for (final a in (j['assemblies'] as List).cast<Map<String, dynamic>>())
          a['id'] as int: AssemblyState(
            places: {
              for (final p in (a['parts'] as List).cast<Map<String, dynamic>>())
                p['id'] as int: Placement.of([for (final v in p['place'] as List) (v as num).toDouble()]),
            },
            freedom: {
              for (final p in (a['parts'] as List).cast<Map<String, dynamic>>()) p['id'] as int: p['freedom'] as int,
            },
            problems: {
              for (final m in (a['mates'] as List).cast<Map<String, dynamic>>())
                if (m['message'] != '') m['id'] as int: m['message'] as String,
            },
          ),
      },
      viewProblems: {
        for (final v in (j['views'] as List).cast<Map<String, dynamic>>()) v['id'] as int: v['message'] as String,
      },
    );
  }

  /// The document's revision it was built from.
  final int revision;

  /// In the order they are built.
  final List<PartStep> steps;

  /// The bodies that have a solid.
  final Set<int> bodies;

  /// The lowest and the highest corner of all that shows, whole. Null: nothing does.
  final (Point3, Point3)? box;

  /// Why something isn't cut open although it should be, or ''.
  final String sectionProblem;

  /// By id. While a part is dragged its places are here, not in the document.
  final Map<int, AssemblyState> assemblies;

  /// How many triangles they are shown with.
  final int triangles;

  /// The dimensions, leaders and centre marks of the shown sheet whose edge is gone.
  final Set<int> lost;

  /// Why a view of the shown sheet doesn't show everything.
  final Map<int, String> viewProblems;

  /// Why imported meshes that can't be shown can't.
  final Map<int, String> meshProblems;

  PartStep? step(int id) {
    for (final s in steps) {
      if (s.id == id) return s;
    }
    return null;
  }
}

/// Something at a point of the 3D view.
final class ShapeHit {
  const ShapeHit(this.ref, this.owner, this.point, this.pixels);

  static List<ShapeHit> parse(String text) => [
        for (final h in (jsonDecode(text) as List).cast<Map<String, dynamic>>())
          ShapeHit(ShapeRef.fromJson(h['ref'] as Map<String, dynamic>), h['owner'] as int, _point3(h['point']),
              (h['pixels'] as num).toDouble()),
      ];

  /// A `face` or `edge` of a body, or an `area` or `curve` of a sketch.
  final ShapeRef ref;

  /// The body or sketch.
  final int owner;
  final Point3 point;

  /// How far beside it the point is, in device pixels.
  final double pixels;
}

/// What a face or edge is. For a `plane` [point] is the middle of the face and [direction] leads out
/// of the solid; for a `line` they are its middle and its direction; for a `cylinder`, `cone`,
/// `torus` or `circle` the centre and the axis; a `sphere` has only a centre. `other` has neither.
typedef ShapeInfo = ({String type, Point3 point, Point3 direction, double radius});

/// How long the part of [AiocadDocument.measureSpeed] took, in ms.
final class PartSpeed {
  const PartSpeed({required this.features, required this.triangles, required this.build, required this.change});

  factory PartSpeed.fromJson(String text) {
    final j = jsonDecode(text) as Map<String, dynamic>;
    return PartSpeed(
      features: j['features'] as int,
      triangles: j['triangles'] as int,
      build: (j['build'] as num).toDouble(),
      change: (j['change'] as num).toDouble(),
    );
  }

  final int features, triangles;

  /// From nothing, and after changing the thickness of its walls.
  final double build, change;
}

/// How fine an STL file is: the furthest a triangle is from the surface, in mm, and the largest turn
/// between neighbours, in degrees.
enum StlFineness {
  coarse(0.2, 30),
  normal(0.05, 15),
  fine(0.01, 5);

  const StlFineness(this.deviation, this.angle);
  final double deviation, angle;
}

/// What solids are written as: STL for printing (mm), STEP and IGES for other CAD (mm, with names and
/// colours), glTF (one .glb file) and OBJ (a zip archive with its colours) for renderers.
enum SolidFormat {
  stl('stl'),
  step('step'),
  iges('igs'),
  gltf('glb'),
  obj('zip');

  const SolidFormat(this.extension);
  final String extension;

  /// Triangles: how fine they are matters. The others are exact.
  bool get meshed => this != step && this != iges;

  /// They also hold a plan as it is in 3D.
  bool get scene => this == gltf || this == obj;
}

/// What [DocumentParts.exportStl] and [DocumentParts.exportStep] wrote.
final class PartExport {
  const PartExport({
    required this.bodies,
    required this.bytes,
    this.failed = const [],
    this.triangles = 0,
    this.closed = true,
  });

  static PartExport _parse(String text) {
    final j = jsonDecode(text) as Map<String, dynamic>;
    return PartExport(
      bodies: j['bodies'] as int,
      bytes: j['bytes'] as int,
      failed: (j['failed'] as List).cast<int>(),
      triangles: j['triangles'] as int? ?? 0,
      closed: j['closed'] as bool? ?? true,
    );
  }

  final int bodies, bytes;

  /// The steps that failed, whose work the solids lack.
  final List<int> failed;

  /// STL, glTF and OBJ: the triangles; and STL: whether they leave no gaps, as 3D printing needs.
  final int triangles;
  final bool closed;
}

/// The sizes of faces, edges or bodies, and how two of them lie to each other. Null: it doesn't
/// apply. Millimetres and degrees.
final class PartMeasurement {
  const PartMeasurement({
    this.length,
    this.area,
    this.volume,
    this.radius,
    this.size,
    this.distance,
    this.from,
    this.to,
    this.angle,
    this.axes,
    this.mass,
    this.centre,
  });

  static PartMeasurement _parse(String text) {
    final j = jsonDecode(text) as Map<String, dynamic>;
    double? n(String key) => (j[key] as num?)?.toDouble();
    Point3? p(String key) => j[key] == null ? null : _point3(j[key]);
    return PartMeasurement(
      length: n('length'),
      area: n('area'),
      volume: n('volume'),
      radius: n('radius'),
      size: p('size'),
      distance: n('distance'),
      from: p('from'),
      to: p('to'),
      angle: n('angle'),
      axes: n('axes'),
      mass: n('mass'),
      centre: p('centre'),
    );
  }

  /// Of all that was measured together: edges, faces or bodies.
  final double? length, area, volume;

  /// Of one round face or edge.
  final double? radius;

  /// Of bodies, along X, Y and Z.
  final Point3? size;

  /// The shortest between two, and where that is.
  final double? distance;
  final Point3? from, to;

  /// Between two flat faces (inside the solid), or lines (at most 90).
  final double? angle;

  /// Of bodies, in kg, if it is known what all of them are made of.
  final double? mass;

  /// Of bodies: the centre of their mass, or of their volume if none is known.
  final Point3? centre;

  /// Between the axes or centres of two round ones.
  final double? axes;
}

/// The camera of the 3D view, to place overlays. Logical pixels.
final class Camera3D {
  const Camera3D(this.eye, this.forward, this.right, this.up, this.scale, this.centre, this.seq,
      {this.parallel = false});

  factory Camera3D.fromNative(ac_camera c, double pixelRatio) {
    Point3 v(Array<Double> a) => (x: a[0], y: a[1], z: a[2]);
    return Camera3D(v(c.eye), v(c.forward), v(c.right), v(c.up), c.pixels_per_unit / pixelRatio,
        Offset(c.width / 2, c.height / 2) / pixelRatio, c.seq,
        parallel: c.parallel != 0);
  }

  final Point3 eye, forward, right, up;
  final double scale;
  final Offset centre;

  /// Changes whenever the camera does.
  final int seq;

  /// Showing a sketch: nothing gets smaller with its distance.
  final bool parallel;

  static double _dot(Point3 a, Point3 b) => a.x * b.x + a.y * b.y + a.z * b.z;

  /// What shows at a point of the view: a line from a point along a direction (of length 1).
  (Point3, Point3) ray(Offset screen) {
    final d = (screen - centre) / scale;
    if (parallel) return (_sum(_sum(eye, right, d.dx), up, -d.dy), forward);
    final v = _sum(_sum(forward, right, d.dx), up, -d.dy);
    final n = math.sqrt(_dot(v, v));
    return (eye, (x: v.x / n, y: v.y / n, z: v.z / n));
  }

  /// Where a point shows, or null if it is behind the eye.
  Offset? project(Point3 p) {
    final d = (x: p.x - eye.x, y: p.y - eye.y, z: p.z - eye.z);
    final depth = _dot(d, forward);
    if (!parallel && depth <= 1e-6) return null;
    return centre + Offset(_dot(d, right), -_dot(d, up)) * (parallel ? scale : scale / depth);
  }
}

Point3 _sum(Point3 a, Point3 b, [double times = 1]) => (x: a.x + b.x * times, y: a.y + b.y * times, z: a.z + b.z * times);
Point3 _cross(Point3 a, Point3 b) => (x: a.y * b.z - a.z * b.y, y: a.z * b.x - a.x * b.z, z: a.x * b.y - a.y * b.x);

/// A step's main size in space, to be dragged in the view.
final class PartHandle {
  const PartHandle({
    required this.angle,
    required this.property,
    required this.point,
    required this.direction,
    required this.axis,
    required this.scale,
  });

  /// An angle in degrees about the axis through [axis] along [direction]; else a length from [point]
  /// along [direction].
  final bool angle;
  final String property;
  final Point3 point, direction, axis;

  /// How much of the size shows at the handle: half of it if the solid grows both ways.
  final double scale;

  /// Where the handle is at a size.
  Point3 at(double value) {
    if (!angle) return _sum(point, direction, value * scale);
    final a = value * scale * math.pi / 180;
    final along = Camera3D._dot(_sum(point, axis, -1), direction);
    final centre = _sum(axis, direction, along);
    final arm = _sum(point, centre, -1);
    return _sum(_sum(centre, arm, math.cos(a)), _cross(direction, arm), math.sin(a));
  }

  /// The size with the handle under a point of the view, or null where that says nothing (looking
  /// along a length, or at an angle from the side). An angle is the one nearest [near].
  double? under(Camera3D camera, Offset screen, {double near = 0}) {
    final (from, ray) = camera.ray(screen);
    if (!angle) {
      // Where the line comes closest to the ray.
      final across = _cross(direction, ray);
      final d = Camera3D._dot(across, across);
      if (d < 1e-3) return null;
      final between = _sum(from, point, -1);
      return Camera3D._dot(_cross(between, ray), across) / d / scale;
    }
    final facing = Camera3D._dot(ray, direction);
    if (facing.abs() < 0.05) return null;
    final along = Camera3D._dot(_sum(point, axis, -1), direction);
    final centre = _sum(axis, direction, along);
    final t = Camera3D._dot(_sum(centre, from, -1), direction) / facing;
    if (t <= 0) return null;
    final to = _sum(_sum(from, ray, t), centre, -1), arm = _sum(point, centre, -1);
    final a = math.atan2(Camera3D._dot(_cross(arm, to), direction), Camera3D._dot(arm, to)) * 180 / math.pi / scale;
    final turn = 360 / scale;
    return a + ((near - a) / turn).round() * turn;
  }
}

extension DocumentParts on AiocadDocument {
  AiocadJob<PartExport> _export(String path, Map<String, Object?> options) => using((arena) {
        final cPath = path.toNativeUtf8(allocator: arena).cast<Char>();
        final cOptions = jsonEncode(options).toNativeUtf8(allocator: arena).cast<Char>();
        return AiocadJob.start(
            core,
            (cb, out) => core.raw.ac_job_export_part(handle, cPath, cOptions, cb, nullptr, out),
            (core, job) =>
                PartExport._parse(core.readString((buf, cap, len) => core.raw.ac_job_report(job, buf, cap, len))));
      });

  /// Writes the solids: all bodies that show, or [bodies], or the parts of an [assembly]. glTF and OBJ also
  /// have the plan, unless bodies or an assembly are given.
  AiocadJob<PartExport> exportSolids(String path, SolidFormat format,
          {StlFineness fineness = StlFineness.normal, String title = '', List<int> bodies = const [], int assembly = 0}) =>
      _export(path, {
        'format': format.name,
        'title': title,
        if (format.meshed) 'deviation': fineness.deviation,
        if (format.meshed) 'angle': fineness.angle,
        'bodies': bodies,
        if (assembly != 0) 'assembly': assembly,
      });

  /// Writes the solids as binary STL in mm to a local path: all bodies that show, or [bodies], or the
  /// parts of an [assembly] where they are.
  AiocadJob<PartExport> exportStl(String path,
          {StlFineness fineness = StlFineness.normal, List<int> bodies = const [], int assembly = 0}) =>
      _export(path, {
        'format': 'stl',
        'deviation': fineness.deviation,
        'angle': fineness.angle,
        'bodies': bodies,
        if (assembly != 0) 'assembly': assembly,
      });

  /// As [exportStl], as STEP with names and colours; an [assembly] as one. [title] goes into the file.
  AiocadJob<PartExport> exportStep(String path, {String title = '', List<int> bodies = const [], int assembly = 0}) =>
      _export(path, {'format': 'step', 'title': title, 'bodies': bodies, if (assembly != 0) 'assembly': assembly});

  /// Measures faces, edges and bodies (kind `body`) of the solids as they are now.
  AiocadJob<PartMeasurement> measure(List<ShapeRef> shapes) => using((arena) {
        final text = jsonEncode(shapes).toNativeUtf8(allocator: arena).cast<Char>();
        return AiocadJob.start(
            core,
            (cb, out) => core.raw.ac_job_measure(handle, text, cb, nullptr, out),
            (core, job) => PartMeasurement._parse(
                core.readString((buf, cap, len) => core.raw.ac_job_report(job, buf, cap, len))));
      });

  /// Adds a box as a body, a sketch with two dimensions and an extrude. Returns the body.
  int addBox({
    double x = 0,
    double y = 0,
    double z = 0,
    double width = 120,
    double depth = 80,
    double height = 40,
    String? name,
  }) =>
      using((arena) {
        final out = arena<Uint64>();
        final n = name == null ? nullptr : name.toNativeUtf8(allocator: arena).cast<Char>();
        core.check(core.raw.ac_document_add_box(handle, x, y, z, width, depth, height, n, out));
        return out.value;
      });

  List<int> _list(int Function(Pointer<Uint64> ids, int capacity, Pointer<Size> count) read) => using((arena) {
        final count = arena<Size>();
        core.check(read(nullptr, 0, count));
        final n = count.value;
        final ids = arena<Uint64>(n == 0 ? 1 : n);
        core.check(read(ids, n, count));
        return List<int>.generate(count.value < n ? count.value : n, (i) => ids[i]);
      });

  /// Every step in the order it is built.
  List<int> get steps => _list((ids, n, count) => core.raw.ac_document_steps(handle, ids, n, count));

  /// The steps that can't exist without [step], itself included.
  List<int> stepsWith(int step) =>
      _list((ids, n, count) => core.raw.ac_document_steps_with(handle, step, ids, n, count));

  /// Moves a step to just before another one, or to the end (0).
  void moveStep(int step, {int before = 0}) =>
      core.check(core.raw.ac_document_move_step(handle, step, before));

  /// Builds up to (not including) [step]; 0: everything.
  void rollTo(int step) => core.check(core.raw.ac_document_roll_to(handle, step));

  /// The first step after the rollback bar, or 0.
  int get rollback => getRef(AC_ENTITY_DOCUMENT, 'rollback').id;

  /// Deletes [stepsWith], with what is drawn on its sketches and bodies left empty.
  void removeStep(int step) => core.check(core.raw.ac_document_remove_step(handle, step));

  /// Deletes a body with every step on it, and the sketches that only those used.
  void removeBody(int body) => core.check(core.raw.ac_document_remove_body(handle, body));

  /// Adds curves to [sketch] that follow these edges, and the edges of these faces, of the solids;
  /// those it has already are left out. One undo step, or part of the open edit.
  List<int> project(int sketch, List<ShapeRef> shapes) => using((arena) {
        final text = jsonEncode(shapes).toNativeUtf8(allocator: arena).cast<Char>();
        const room = 1024;
        final ids = arena<Uint64>(room);
        final count = arena<Size>();
        core.check(core.raw.ac_document_project(handle, sketch, text, ids, room, count));
        return List<int>.generate(count.value < room ? count.value : room, (i) => ids[i]);
      });

  /// The sketches a step is made of.
  List<int> sketchesOf(int step) => switch (entityType(step)) {
        'extrude' || 'revolve' || 'hole' => [getRef(step, 'sketch').id],
        'sweep' => [getRef(step, 'sketch').id, getRef(step, 'path').id],
        'loft' => getRefs(step, 'sections'),
        _ => const [],
      };

  /// What a face or edge of the solids is. Throws if they don't have it.
  ShapeInfo describeShape(ShapeRef ref) => using((arena) {
        final text = jsonEncode(ref).toNativeUtf8(allocator: arena).cast<Char>();
        final j = jsonDecode(core.readString((b, c, l) => core.raw.ac_part_describe(handle, text, b, c, l)))
            as Map<String, dynamic>;
        return (
          type: j['type'] as String,
          point: _point3(j['point']),
          direction: _point3(j['direction']),
          radius: (j['radius'] as num).toDouble(),
        );
      });

  /// Where a handle for a step's main size goes, or null: it has none, or what it works on isn't
  /// there.
  PartHandle? partHandle(int step) => using((arena) {
        final j = jsonDecode(core.readString((b, c, l) => core.raw.ac_part_handle(handle, step, b, c, l)))
            as Map<String, dynamic>;
        if (j['kind'] == '') return null;
        return PartHandle(
          angle: j['kind'] == 'angle',
          property: j['property'] as String,
          point: _point3(j['point']),
          direction: _point3(j['direction']),
          axis: _point3(j['axis']),
          scale: (j['scale'] as num).toDouble(),
        );
      });

  /// The solids as last built. They follow an edit a little later: see [partBusy] and [builds].
  PartState get partState =>
      PartState.fromJson(core.readString((b, c, l) => core.raw.ac_part_state(handle, b, c, l)));

  /// A file at [path] is there while solids are being built, so that the next start can tell that
  /// building them ended the app. It holds the document if the build adds a step, and is empty
  /// otherwise. Set it before anything asks for solids.
  void guardBuilds(String path) => using((arena) =>
      core.check(core.raw.ac_part_set_guard(handle, path.toNativeUtf8(allocator: arena).cast())));

  /// Cuts everything open in the 3D view, on screen only: what is on the side of the plane that
  /// `direction` points to is gone. Null: everything shows whole. It follows a little later.
  void setSection(({Point3 point, Point3 direction})? plane) => using((arena) {
        if (plane == null) return core.check(core.raw.ac_part_set_section(handle, nullptr));
        final (:point, :direction) = plane;
        final p = arena<Double>(6);
        for (final (i, v) in [point.x, point.y, point.z, direction.x, direction.y, direction.z].indexed) {
          p[i] = v;
        }
        core.check(core.raw.ac_part_set_section(handle, p));
      });

  /// Adds a body to an assembly, in the open edit: the first where the body is, and fixed, others
  /// beside the parts that are there. Returns the instance.
  int addInstance(int assembly, int body) => using((arena) {
        final out = arena<Uint64>();
        core.check(core.raw.ac_part_add_instance(handle, assembly, body, out));
        return out.value;
      });

  /// Drags a part of an assembly by [from], a point on it where the document has it, towards [to], as
  /// far as its mates let it. Only the 3D view and [partState] show it until [dropPart].
  void dragPart(int instance, Point3 from, Point3 to) => using((arena) {
        final p = arena<Double>(6);
        for (final (i, v) in [from.x, from.y, from.z, to.x, to.y, to.z].indexed) {
          p[i] = v;
        }
        core.check(core.raw.ac_part_drag(handle, instance, p, p + 3));
      });

  /// Ends [dragPart]: the places are stored as one edit called [label], or forgotten (null). Whether
  /// anything was stored.
  bool dropPart(String? label) => using((arena) {
        final moved = arena<Int32>();
        core.check(core.raw.ac_part_drop(
            handle, label == null ? nullptr : label.toNativeUtf8(allocator: arena).cast(), moved));
        return moved.value != 0;
      });

  /// Whether newer solids are on their way.
  bool get partBusy => core.raw.ac_part_busy(handle, nullptr) != 0;

  /// How far they are, 0 to 1.
  double get partProgress => using((arena) {
        final out = arena<Double>();
        core.raw.ac_part_busy(handle, out);
        return out.value;
      });
}
