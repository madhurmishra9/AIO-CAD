// SPDX-License-Identifier: GPL-3.0-or-later
// Parts (M5, ADR-021): the steps that make them, the state of their solids, and what a point of
// the 3D view hits.
import 'dart:convert';
import 'dart:ffi';
import 'dart:ui' show Offset;

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';
import 'document.dart';

/// Types of steps, in the order they are offered.
const stepTypes = ['sketch', 'extrude', 'revolve', 'fillet', 'chamfer', 'shell', 'combine'];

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

/// The solids of a document as last built.
final class PartState {
  const PartState({this.revision = 0, this.steps = const [], this.bodies = const {}});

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
    );
  }

  /// The document's revision it was built from.
  final int revision;

  /// In the order they are built.
  final List<PartStep> steps;

  /// The bodies that have a solid.
  final Set<int> bodies;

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

  /// Where a point shows, or null if it is behind the eye.
  Offset? project(Point3 p) {
    final d = (x: p.x - eye.x, y: p.y - eye.y, z: p.z - eye.z);
    final depth = _dot(d, forward);
    if (!parallel && depth <= 1e-6) return null;
    return centre + Offset(_dot(d, right), -_dot(d, up)) * (parallel ? scale : scale / depth);
  }
}

extension DocumentParts on AiocadDocument {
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

  /// The solids as last built. They follow an edit a little later: see [partBusy] and [builds].
  PartState get partState =>
      PartState.fromJson(core.readString((b, c, l) => core.raw.ac_part_state(handle, b, c, l)));

  /// Whether newer solids are on their way.
  bool get partBusy => core.raw.ac_part_busy(handle, nullptr) != 0;

  /// How far they are, 0 to 1.
  double get partProgress => using((arena) {
        final out = arena<Double>();
        core.raw.ac_part_busy(handle, out);
        return out.value;
      });
}
