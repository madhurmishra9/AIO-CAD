// SPDX-License-Identifier: GPL-3.0-or-later
/// AIO-CAD engine access for the Flutter app.
///
/// - [AiocadCore]: synchronous FFI access to the C ABI in `bindings/aiocad_core.h`.
/// - [AiocadDocument]: the document model (entities, transactions, undo, files).
/// - [Expressions]: field input with units and variables ([AiocadCore.evaluate]).
/// - [DrawingEdits]: move, copy, rotate, scale, mirror, trim, extend, offset and fillet.
/// - [DocumentRules]: constraints that fit a selection, and degrees of freedom.
/// - [DocumentParts]: steps, bodies and the state of their solids.
/// - [DocumentSheets]: drawing sheets and the views on them.
/// - [ModelFile]: other programs' 3D files.
/// - [AiocadJob]: long engine operations as Futures with progress and cancel.
/// - [AiocadViewport] / [AiocadViewportController]: the native viewport shown through a
///   Flutter [Texture] (ADR-006): the 3D orbit view, or Draft mode's plan view ([View2D]).
library;

export 'src/core.dart';
export 'src/document.dart';
export 'src/dxf.dart';
export 'src/edit.dart';
export 'src/expr.dart';
export 'src/job.dart';
export 'src/model.dart';
export 'src/opened_files.dart';
export 'src/part.dart';
export 'src/pdf.dart';
export 'src/plan.dart';
export 'src/rule_drag.dart';
export 'src/rules.dart';
export 'src/sheet.dart';
export 'src/snap.dart';
export 'src/view2d.dart';
export 'src/viewport.dart';
