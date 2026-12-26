// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * aiocad_core.h — the only public interface of the AIO-CAD engine (ADR-002).
 *
 * Rules:
 *  - Plain C99. No C++ types, no exceptions across this boundary, no enum-typed parameters.
 *  - Functions return AC_OK (0) or a negative AC_ERR_* code; details via ac_last_error()
 *    (thread-local, valid until the next failing call on the same thread).
 *  - Opaque handles are created/destroyed only through this API.
 *  - Functions marked [any thread] may be called from any thread; others say otherwise.
 *
 * Dart bindings are generated from this file by ffigen (bindings/ffigen.yaml).
 */
#ifndef AIOCAD_CORE_H
#define AIOCAD_CORE_H

#include <stdint.h>
#include <stddef.h>

#if defined(_WIN32)
#  if defined(AIOCAD_CORE_BUILD)
#    define AC_API __declspec(dllexport)
#  else
#    define AC_API __declspec(dllimport)
#  endif
#else
#  define AC_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ status */

/* Status codes returned as int32_t. */
enum {
  AC_OK = 0,
  AC_ERR_INVALID_ARGUMENT = -1,
  AC_ERR_GEOMETRY = -2,
  AC_ERR_RENDER = -3,
  AC_ERR_IO = -4,
  AC_ERR_NOT_FOUND = -5,  /* no such entity or property */
  AC_ERR_STATE = -6,      /* not valid now, e.g. no open transaction, nothing to undo */
  AC_ERR_FORMAT = -7,     /* malformed, unsupported or newer file */
  AC_ERR_CANCELLED = -8,  /* job cancelled */
  AC_ERR_CONFLICT = -9,   /* constraints prevent the edit: see ac_document_conflicts */
  AC_ERR_REDUNDANT = -10, /* a new constraint says nothing new: see ac_document_conflicts */
  AC_ERR_INTERNAL = -100
};

/** Message for the last failure on the calling thread, or "" if none. [any thread] */
AC_API const char* ac_last_error(void);

/* ----------------------------------------------------------------- version */

/** Engine version string, e.g. "1.0.0". Static storage. [any thread] */
AC_API const char* ac_version(void);
/** OCCT version string, e.g. "7.9.3". Static storage. [any thread] */
AC_API const char* ac_occt_version(void);
/** Filament version string, e.g. "1.82.0" (or "none" if built without rendering). [any thread] */
AC_API const char* ac_renderer_version(void);

/* ------------------------------------------------------------------- crash */

/**
 * From now on, a crash of this process adds some lines to the file at path (UTF-8): what happened and where.
 * The system's own handling follows. "" stops it. Nothing is sent anywhere. [any thread]
 */
AC_API int32_t ac_crash_log_start(const char* path);

/* ---------------------------------------------------------------- geometry */

/** Volume (mm^3) of an OCCT box of the given size (mm). M0 smoke test of the kernel. [any thread] */
AC_API int32_t ac_box_volume(double w, double h, double d, double* out_volume);

/** Triangle and edge-segment counts of the meshed box. [any thread] */
AC_API int32_t ac_box_mesh_stats(double w, double h, double d,
                                 int32_t* out_triangles, int32_t* out_edge_segments);

/* ---------------------------------------------------------------- document */
/*
 * A document holds entities with stable 64-bit ids. Every change happens inside a transaction
 * (begin ... commit); each committed transaction is one undo step.
 *
 * Threading: one thread edits a document (the UI); getters may be called from any thread.
 * Getters see the open transaction's pending state when one is open, so the editing thread can
 * read back what it just changed.
 *
 * Strings out: the caller passes a buffer; at most capacity-1 bytes plus a NUL are written and
 * *out_len receives the full length. If *out_len >= capacity, call again with a bigger buffer.
 *
 * Lengths are millimetres; angles are degrees.
 */

typedef struct ac_document ac_document;

/* Property value kinds (ac_document_get_kind). */
enum {
  AC_VALUE_NUMBER = 0,
  AC_VALUE_INT = 1,
  AC_VALUE_BOOL = 2,
  AC_VALUE_STRING = 3,
  AC_VALUE_COLOUR = 4, /* uint32 0xRRGGBBAA; 0 = by layer */
  AC_VALUE_REF = 5,    /* entity id */
  AC_VALUE_POINT = 6,  /* x, y in mm */
  AC_VALUE_POINTS = 7, /* (x, y, w) triples: w is a polyline bulge or a spline weight */
  AC_VALUE_NUMBERS = 8, /* doubles, e.g. spline knots */
  AC_VALUE_ANCHORS = 9, /* references to parts of entities (ac_document_set_anchors) */
  AC_VALUE_SHAPES = 10, /* references to faces, edges and sketch areas (ac_document_set_shapes) */
  AC_VALUE_STRINGS = 11, /* texts, as a JSON list (ac_document_set_strings) */
  AC_VALUE_REFS = 12     /* entity ids (ac_document_set_refs) */
};

/* Ids of the entities every document has. */
#define AC_ENTITY_DOCUMENT ((uint64_t)1) /* settings: "units", "current_layer" */
#define AC_ENTITY_DEFAULT_LAYER ((uint64_t)2)

/** New document with the settings entity and layer "0". [any thread] */
AC_API int32_t ac_document_create(ac_document** out);
/** Release a document. Viewports showing it keep their own reference. [any thread] */
AC_API void ac_document_destroy(ac_document* doc);

/** Increments on every commit, undo and redo. [any thread] */
AC_API uint64_t ac_document_revision(const ac_document* doc);
/** 1 if there are changes since the last save or load, else 0. [any thread] */
AC_API int32_t ac_document_is_dirty(const ac_document* doc);
/** Mark the current state as saved (the save job does this itself) or as unsaved (dirty=1). */
AC_API void ac_document_set_dirty(ac_document* doc, int32_t dirty);

AC_API int32_t ac_document_begin(ac_document* doc, const char* label);
/**
 * Apply the transaction: compute expressions, move geometry so that constraints hold (ADR-020),
 * validate. On failure nothing changes, the transaction is discarded and an error is returned;
 * AC_ERR_CONFLICT if constraints prevent it (ac_document_conflicts names them).
 */
AC_API int32_t ac_document_commit(ac_document* doc);
/** In an open transaction: refuse new constraints and driving dimensions that say nothing new
 * (AC_ERR_REDUNDANT; ac_document_conflicts then names what already implies them). */
AC_API int32_t ac_document_strict_rules(ac_document* doc);
/**
 * The constraints that fit a selection, best first, as text: a line per kind, holding the kind
 * and then the anchors (see ac_document_set_anchors) of each constraint to add, separated by
 * tabs. Constraints that exist already are left out. Empty if nothing fits. Strings per the usual
 * buffer protocol.
 */
AC_API int32_t ac_document_suggest_rules(const ac_document* doc, const uint64_t* ids, size_t count, char* buf,
                                         size_t capacity, size_t* out_len);
/**
 * In an open transaction: add those of `rules` (lines as ac_document_suggest_rules gives them) that
 * hold as things are and say something new. *out_added (may be NULL): how many. For constraints
 * that come with drawing something; the rest are left out without an error.
 */
AC_API int32_t ac_document_add_fitting_rules(ac_document* doc, const char* rules, size_t* out_added);
/** The part of an entity nearest (x, y), as in anchors: a point of it or, with curve != 0, a
 * line, circle, arc or ellipse. Of a sketch: its origin or the nearer axis. AC_ERR_INVALID_ARGUMENT
 * if it has none. */
AC_API int32_t ac_document_nearest_part(const ac_document* doc, uint64_t id, double x, double y, int32_t curve,
                                        char* buf, size_t capacity, size_t* out_len);
/** 1 if a constraint or driving dimension holds the entity, else 0. */
AC_API int32_t ac_document_is_constrained(const ac_document* doc, uint64_t id);
/** Does a hatch follow the objects around it? 0: it isn't attached to any, 1: yes, 2: they no longer
 * close, so it keeps its last shape. 0 for other entities. */
AC_API int32_t ac_document_hatch_state(const ac_document* doc, uint64_t id);
/** Where a part of an entity is, as in anchors ("start", "v3"). AC_ERR_INVALID_ARGUMENT if the part
 * isn't a point of it. */
AC_API int32_t ac_document_anchor_point(const ac_document* doc, uint64_t id, const char* part, double* out_x,
                                        double* out_y);
/** How many constraints the last commit removed, and dimensions it stopped from driving, because
 * the geometry they were on went or changed (not counting ones that were deleted themselves). */
AC_API int32_t ac_document_lost_rules(const ac_document* doc, size_t* out_count);
/** The constraints and dimensions named by the last commit that failed because of them. Writes
 * min(count, capacity) ids (may be NULL). */
AC_API int32_t ac_document_conflicts(const ac_document* doc, uint64_t* ids, size_t capacity, size_t* out_count);
AC_API void ac_document_abort(ac_document* doc);

/** Create an entity with default properties. name may be NULL or "" for an automatic name ("Layer 3"). */
AC_API int32_t ac_document_create_entity(ac_document* doc, const char* type, const char* name, uint64_t* out_id);
AC_API int32_t ac_document_remove_entity(ac_document* doc, uint64_t id);

/**
 * Pictures (M6b). An `image` entity shows the picture its `media` names. Adding one is no edit and
 * needs no transaction; a picture that no image shows is left out when saving. PNG or JPEG, at
 * most 32 MB and 40 million pixels (AC_ERR_FORMAT). `id_buf` gets its name, 64 characters and a
 * null. The size is that of the picture the right way up (photos say how they are turned).
 */
AC_API int32_t ac_document_add_picture(ac_document* doc, const uint8_t* bytes, size_t size, char* id_buf, size_t capacity,
                                       int32_t* out_width, int32_t* out_height);
/** AC_ERR_NOT_FOUND if the document doesn't have it: it was missing or damaged in the file. */
AC_API int32_t ac_document_picture_size(const ac_document* doc, const char* id, int32_t* out_width, int32_t* out_height);
/**
 * Fonts (M8, ADR-026). Checks a TrueType or OpenType font (AC_ERR_FORMAT; at most 32 MB), keeps it in
 * the document and gives the `font` entity it has: one there already, or a new one, for which a
 * transaction must be open. A text's `font` is that entity's `media`. `file_name` may be NULL.
 */
AC_API int32_t ac_document_add_font(ac_document* doc, const uint8_t* bytes, size_t size, const char* file_name, uint64_t* out_id);
AC_API int32_t ac_document_rename_entity(ac_document* doc, uint64_t id, const char* name);

AC_API int32_t ac_document_set_number(ac_document* doc, uint64_t id, const char* prop, double value);
AC_API int32_t ac_document_set_int(ac_document* doc, uint64_t id, const char* prop, int64_t value);
AC_API int32_t ac_document_set_bool(ac_document* doc, uint64_t id, const char* prop, int32_t value);
AC_API int32_t ac_document_set_string(ac_document* doc, uint64_t id, const char* prop, const char* value);
AC_API int32_t ac_document_set_colour(ac_document* doc, uint64_t id, const char* prop, uint32_t rgba);
AC_API int32_t ac_document_set_ref(ac_document* doc, uint64_t id, const char* prop, uint64_t target);

/** Ids of all entities (type NULL or "") or of one type, ascending. Writes min(count, capacity). */
AC_API int32_t ac_document_list(const ac_document* doc, const char* type, uint64_t* ids, size_t capacity,
                                size_t* out_count);
/** As ac_document_list, of what is on a sketch or in a block, or with 0 in the drawing. A constraint
 * is where the objects it joins are. */
AC_API int32_t ac_document_list_in(const ac_document* doc, const char* type, uint64_t space, uint64_t* ids,
                                   size_t capacity, size_t* out_count);
/** 1 if the entity exists. [any thread] */
AC_API int32_t ac_document_exists(const ac_document* doc, uint64_t id);
AC_API int32_t ac_document_entity_type(const ac_document* doc, uint64_t id, char* buf, size_t capacity,
                                       size_t* out_len);
AC_API int32_t ac_document_entity_name(const ac_document* doc, uint64_t id, char* buf, size_t capacity,
                                       size_t* out_len);
AC_API int32_t ac_document_get_kind(const ac_document* doc, uint64_t id, const char* prop, int32_t* out_kind);
AC_API int32_t ac_document_get_number(const ac_document* doc, uint64_t id, const char* prop, double* out);
AC_API int32_t ac_document_get_int(const ac_document* doc, uint64_t id, const char* prop, int64_t* out);
AC_API int32_t ac_document_get_bool(const ac_document* doc, uint64_t id, const char* prop, int32_t* out);
AC_API int32_t ac_document_get_string(const ac_document* doc, uint64_t id, const char* prop, char* buf,
                                      size_t capacity, size_t* out_len);
AC_API int32_t ac_document_get_colour(const ac_document* doc, uint64_t id, const char* prop, uint32_t* out);
AC_API int32_t ac_document_get_ref(const ac_document* doc, uint64_t id, const char* prop, uint64_t* out);

AC_API int32_t ac_document_set_point(ac_document* doc, uint64_t id, const char* prop, double x, double y);
AC_API int32_t ac_document_get_point(const ac_document* doc, uint64_t id, const char* prop, double* out_x,
                                     double* out_y);
/** xyw holds count (x, y, w) triples. */
AC_API int32_t ac_document_set_points(ac_document* doc, uint64_t id, const char* prop, const double* xyw,
                                      size_t count);
/** Writes min(count, capacity) triples to xyw (may be NULL); *out_count = the number of points. */
AC_API int32_t ac_document_get_points(const ac_document* doc, uint64_t id, const char* prop, double* xyw,
                                      size_t capacity, size_t* out_count);
AC_API int32_t ac_document_set_numbers(ac_document* doc, uint64_t id, const char* prop, const double* values,
                                       size_t count);
AC_API int32_t ac_document_get_numbers(const ac_document* doc, uint64_t id, const char* prop, double* values,
                                       size_t capacity, size_t* out_count);
/**
 * References to parts of entities (ADR-020), as text: "<id>" or "<id>:<part>", separated by
 * spaces. Parts: start, end, centre, mid, v<n> (a polyline vertex) and s<n> (a polyline segment); of a sketch: origin, xaxis, yaxis.
 */
AC_API int32_t ac_document_set_anchors(ac_document* doc, uint64_t id, const char* prop, const char* anchors);
AC_API int32_t ac_document_get_anchors(const ac_document* doc, uint64_t id, const char* prop, char* buf,
                                       size_t capacity, size_t* out_len);
/**
 * References to faces, edges and sketch areas (ADR-012), as a JSON list of
 * {"kind": "face" | "edge" | "vertex" | "area", "of": <body or sketch id>, "name", "around", "hint": [numbers]}.
 * The texts and numbers come from the engine: store them as they are.
 */
AC_API int32_t ac_document_set_shapes(ac_document* doc, uint64_t id, const char* prop, const char* json);
AC_API int32_t ac_document_get_shapes(const ac_document* doc, uint64_t id, const char* prop, char* buf,
                                      size_t capacity, size_t* out_len);
/** A list of texts, as JSON: ["a", "b"]. */
AC_API int32_t ac_document_set_strings(ac_document* doc, uint64_t id, const char* prop, const char* json);
AC_API int32_t ac_document_get_strings(const ac_document* doc, uint64_t id, const char* prop, char* buf,
                                       size_t capacity, size_t* out_len);
AC_API int32_t ac_document_set_refs(ac_document* doc, uint64_t id, const char* prop, const uint64_t* ids, size_t count);
/** Writes min(count, capacity) ids (may be NULL); *out_count = how many there are. */
AC_API int32_t ac_document_get_refs(const ac_document* doc, uint64_t id, const char* prop, uint64_t* ids,
                                    size_t capacity, size_t* out_count);

/**
 * Bind a number property to an expression (ADR-018), or unbind it with "". The value is computed on
 * commit and whenever a variable it uses changes. Setting the property's value unbinds it.
 * AC_ERR_INVALID_ARGUMENT on a syntax error (see ac_expr_eval for the position).
 */
AC_API int32_t ac_document_set_expression(ac_document* doc, uint64_t id, const char* prop, const char* text);
/** The expression bound to prop, "" if none. */
AC_API int32_t ac_document_get_expression(const ac_document* doc, uint64_t id, const char* prop, char* buf,
                                          size_t capacity, size_t* out_len);

/** 1/0. [any thread] */
AC_API int32_t ac_document_can_undo(const ac_document* doc);
AC_API int32_t ac_document_can_redo(const ac_document* doc);
AC_API int32_t ac_document_undo_label(const ac_document* doc, char* buf, size_t capacity, size_t* out_len);
AC_API int32_t ac_document_redo_label(const ac_document* doc, char* buf, size_t capacity, size_t* out_len);
AC_API int32_t ac_document_undo(ac_document* doc);
AC_API int32_t ac_document_redo(ac_document* doc);
/** What undo takes back, or 0. The same after what continues it or follows from it. [any thread] */
AC_API uint64_t ac_document_last_edit(const ac_document* doc);
/** In an open transaction: it goes on with that edit, as one undo step, instead of being the next.
 * AC_ERR_STATE if that isn't the last edit. */
AC_API int32_t ac_document_continue_edit(ac_document* doc, uint64_t edit);
/** Undoes that edit for good: redo doesn't bring it back. AC_ERR_STATE if it isn't the last. */
AC_API int32_t ac_document_discard_edit(ac_document* doc, uint64_t edit);

/**
 * Called after every commit, undo and redo, on the thread that made the change, after the
 * document's locks are released. May call getters; must not edit the document.
 */
typedef void (*ac_document_callback)(void* user_data, uint64_t revision);
AC_API int32_t ac_document_add_listener(ac_document* doc, ac_document_callback cb, void* user_data,
                                        uint64_t* out_token);
AC_API void ac_document_remove_listener(ac_document* doc, uint64_t token);
/**
 * Entities changed after `revision` (ascending ids, at most capacity written, *out_count = total).
 * *out_complete = 0 if the change log no longer reaches back that far: treat everything as changed.
 */
AC_API int32_t ac_document_changed_since(const ac_document* doc, uint64_t revision, uint64_t* ids,
                                         size_t capacity, size_t* out_count, int32_t* out_complete);

/* ---------------------------------------------------------------- parts (M5, ADR-021) */
/*
 * A part is made by steps (sketch, extrude, revolve, fillet, chamfer, shell, combine), entities of
 * the document with an order. Its solids are derived: the engine rebuilds them on a thread of its
 * own after every commit, undo and redo. Edits here are one undo step, or part of the open
 * transaction.
 */

/** Add a box as a body, a sketch with two dimensions and an extrude. (x, y, z): its corner with
 * the smallest coordinates. name may be NULL. *out_body: the body. */
AC_API int32_t ac_document_add_box(ac_document* doc, double x, double y, double z, double width, double depth,
                                   double height, const char* name, uint64_t* out_body);
/** Every step in the order it is built, pending ones too. min(count, capacity) ids (may be NULL). */
AC_API int32_t ac_document_steps(const ac_document* doc, uint64_t* ids, size_t capacity, size_t* out_count);
/** Move a step to just before another one, or to the end (0). AC_ERR_INVALID_ARGUMENT if it would
 * come before something it uses, or after something that uses it. */
AC_API int32_t ac_document_move_step(ac_document* doc, uint64_t step, uint64_t before);
/** Build up to (not including) this step; 0: everything. */
AC_API int32_t ac_document_roll_to(ac_document* doc, uint64_t step);
/** The steps that can't exist without this one, itself included, in order. */
AC_API int32_t ac_document_steps_with(const ac_document* doc, uint64_t step, uint64_t* ids, size_t capacity,
                                      size_t* out_count);
/** Delete ac_document_steps_with(), with what is drawn on its sketches and bodies left empty. */
AC_API int32_t ac_document_remove_step(ac_document* doc, uint64_t step);
/** Delete a body with every step on it, and the sketches that only those used. */
AC_API int32_t ac_document_remove_body(ac_document* doc, uint64_t body);
/**
 * Add curves to a sketch that follow edges of the solids, as seen square to its plane: JSON as in
 * ac_document_set_shapes, of edges, and faces for all of their edges. What the sketch has already
 * is left out. min(count, capacity) of the new curves (may be NULL). When a rebuild moves an edge,
 * its curve and what is constrained to it follow, as part of the edit that moved it.
 * AC_ERR_NOT_FOUND if a shape comes after the sketch, AC_ERR_INVALID_ARGUMENT if only a point of it
 * would show, AC_ERR_STATE if the sketch isn't built.
 */
AC_API int32_t ac_document_project(ac_document* doc, uint64_t sketch, const char* shapes, uint64_t* ids, size_t capacity,
                                   size_t* out_count);

/* ---- sheets (ADR-022): entities of type "sheet", with "view"s and drawn entities whose owner they
 * are, in mm of paper from the lower left corner. Every function here is one transaction, or part of
 * the open one. Places are on paper. */
/**
 * A new sheet, behind the others. `options`, JSON: {"name", "paper": "A3", "landscape": true,
 * "projection": "first" | "third", "title": one of ac_sheet_info's title_blocks, "#<id>" for any
 * block, or "" for none, "content": "part" (front, side, top and 3D view) | "model" (all of the
 * drawing or plan) | "", "scale": 1:scale, 0: the largest standard one that fits, "floors":
 * [levels, 0 for the ground floor] shown side by side for "model", "assembly": the one "part" shows
 * instead of the bodies}. NULL: {}.
 */
AC_API int32_t ac_sheet_add(ac_document* doc, const char* options, uint64_t* out_sheet);
/** A view of the bodies, or of an assembly's parts (0: none): "front", "back", "left", "right", "top",
 * "bottom" or "iso", with its middle at (x, y). scale 0: that of the sheet's other views, or one that fits. */
AC_API int32_t ac_sheet_add_view(ac_document* doc, uint64_t sheet, uint64_t assembly, const char* direction, double x,
                                 double y, double scale, uint64_t* out_view);
/** A view of a floor of the drawing or plan (a level, or 0 for the ground floor) between these corners (mm in the drawing), or of all of it if they
 * hold nothing. scale 0: one that fits. */
AC_API int32_t ac_sheet_add_drawing_view(ac_document* doc, uint64_t sheet, double min_x, double min_y, double max_x,
                                         double max_y, double x, double y, double scale, uint64_t floor, uint64_t* out_view);
/** The part from the side of `view` that (x, y) lies on, in line with it. */
AC_API int32_t ac_sheet_project_view(ac_document* doc, uint64_t view, double x, double y, uint64_t* out_view);
/** The part cut along a line over `view`, placed at (x, y): that side also decides which way it looks. */
AC_API int32_t ac_sheet_section_view(ac_document* doc, uint64_t view, double ax, double ay, double bx, double by, double x,
                                     double y, uint64_t* out_view);
/** Put the usual dimensions on a view of the part: its overall size, and its holes with diameters,
 * places and centre marks; what is there already is left alone. The view must be committed.
 * *out_count (may be NULL): how many dimensions and marks were made. */
AC_API int32_t ac_sheet_auto_dimensions(ac_document* doc, uint64_t view, size_t* out_count);
/** What a view takes up of its sheet: min x, min y, max x, max y in mm of paper. */
AC_API int32_t ac_sheet_view_area(const ac_document* doc, uint64_t view, double* out4);
/** Replace the title block (as in ac_sheet_add); fields of the same name keep their text. */
AC_API int32_t ac_sheet_set_title_block(ac_document* doc, uint64_t sheet, const char* title);
/** Another paper size; the title block stays in its corner. */
AC_API int32_t ac_sheet_set_paper(ac_document* doc, uint64_t sheet, const char* paper, int32_t landscape);
AC_API int32_t ac_sheet_copy(ac_document* doc, uint64_t sheet, uint64_t* out_sheet);
/** Move a sheet before another one; 0: to the end. */
AC_API int32_t ac_sheet_move(ac_document* doc, uint64_t sheet, uint64_t before);
/**
 * The committed sheets in their order, and what there is to choose from, as JSON: {"sheets": [{"id",
 * "name", "width", "height", "frame": [x0, y0, x1, y1], "title": the title block's insert or 0,
 * "texts": what "{scale}" and the like stand for}], "title_blocks", "papers", "scales"}.
 */
AC_API int32_t ac_sheet_info(const ac_document* doc, char* buf, size_t capacity, size_t* out_len);
/** What can be filled in on an insert, as JSON: [{"tag", "prompt", "default", "text"}]. Its property
 * "fields" has the texts that aren't the default: [tag, text, tag, text...]. */
AC_API int32_t ac_sheet_fields(const ac_document* doc, uint64_t insert, char* buf, size_t capacity, size_t* out_len);

/**
 * The last finished build, as JSON: {"revision": of the document, "steps": [{"id", "type", "body",
 * "status": "built" | "failed" | "suppressed" | "waiting" (after the rollback bar), "message",
 * "property", "bad": [indexes into that property's references]}], "bodies": [ids with a solid],
 * "meshes": [{"id", "message": why it can't be shown, or ""}], "box": [the least x, y, z and the greatest, of all that shows; or empty],
 * "assemblies": [{"id", "parts": [{"id", "place": as the property, "freedom": in how many ways it can still move, or -1}],
 * "mates": [{"id", "message": why it doesn't hold, or ""}]}],
 * "section": why something isn't cut open although it should be, or "", "triangles": how many they are shown with, "lost": [the dimensions, leaders and centre marks of the
 * shown sheet whose edge is gone, or can't be measured any more], "views": [{"id",
 * "message"} for its views that don't show everything]}.
 */
AC_API int32_t ac_part_state(const ac_document* doc, char* buf, size_t capacity, size_t* out_len);
/**
 * What a face or edge (JSON as one item of ac_document_set_shapes) of the last build is, as JSON:
 * {"type": "plane" | "cylinder" | "cone" | "sphere" | "torus" | "line" | "circle" | "other",
 * "point": [x, y, z], "direction": [x, y, z], "radius"}. A plane's point is the middle of the face
 * and its direction leads out of the solid; a line's are its middle and along it; the others' are
 * their centre and axis. AC_ERR_NOT_FOUND if the solids don't have it.
 */
AC_API int32_t ac_part_describe(const ac_document* doc, const char* shape, char* buf, size_t capacity, size_t* out_len);
/**
 * Where a handle for a step's main size goes, from the last build, as JSON:
 * {"kind": "length" | "angle" | "", "property", "point": [x, y, z], "direction": [x, y, z],
 * "axis": [x, y, z], "scale"}. For a length the handle is `value * scale` from the point along the
 * direction. For an angle it is the point turned by `value * scale` about the axis, which goes
 * through "axis" along the direction (right-handed). "" (nothing else is then meant): it has no
 * such size, or what it works on isn't there.
 */
AC_API int32_t ac_part_handle(const ac_document* doc, uint64_t step, char* buf, size_t capacity, size_t* out_len);
/**
 * A file that is there while solids are being built (NULL or "": none), so that the next start can
 * tell that building them ended the program. It holds the document if the build adds a step, and is
 * empty otherwise. Set it before anything asks for solids: this doesn't start building them.
 */
AC_API int32_t ac_part_set_guard(ac_document* doc, const char* path);
/**
 * Cuts everything open in the 3D view, on screen only. `plane` is a point and the direction towards
 * what is taken away (x, y, z each), or NULL to show everything whole. The faces where a body is cut
 * can be picked and measured; their names contain "0/cut", which no step can use.
 */
AC_API int32_t ac_part_set_section(ac_document* doc, const double* plane);
/**
 * Adds a body to an assembly as an `instance`, in the open transaction: the first where the body is, and
 * fixed, others beside the parts that are there (as last built). It is named after the body.
 */
AC_API int32_t ac_part_add_instance(ac_document* doc, uint64_t assembly, uint64_t body, uint64_t* out);
/**
 * Drags a part of an assembly: `from`, a point on it (x, y, z) where the document has it, goes to
 * `to` as far as the part's mates let it, and what it is joined to comes along. Only the state and
 * the 3D view show it. ac_part_drop ends that: with a label the places are stored as one edit, with
 * NULL all goes back. *out_moved (may be NULL): whether anything was stored.
 */
AC_API int32_t ac_part_drag(ac_document* doc, uint64_t instance, const double* from, const double* to);
AC_API int32_t ac_part_drop(ac_document* doc, const char* label, int32_t* out_moved);
/** 1 while newer solids are on their way; *out_progress (may be NULL): 0 to 1. [any thread] */
AC_API int32_t ac_part_busy(const ac_document* doc, double* out_progress);
/** Block until the solids are those of the document (timeout_ms < 0: no limit). AC_ERR_STATE on timeout. */
AC_API int32_t ac_part_wait_idle(const ac_document* doc, int32_t timeout_ms);
/** Called after every finished build, on the engine's thread, with the document's revision then. */
AC_API int32_t ac_part_add_listener(ac_document* doc, ac_document_callback cb, void* user_data, uint64_t* out_token);
/** Once this returns the listener isn't running and won't be called again. [not from a listener] */
AC_API void ac_part_remove_listener(ac_document* doc, uint64_t token);

/* ---------------------------------------------------------------- 2D edits (M2) */
/*
 * Each edit is one undo step, or part of the open transaction. Points are document mm. Entities
 * on locked layers can't be edited (AC_ERR_INVALID_ARGUMENT). Id lists out: min(count, capacity)
 * ids are written to out_ids (may be NULL) and *out_count is the count.
 */

/**
 * Move, rotate, uniformly scale or mirror entities by x' = a·x + b·y + tx, y' = c·x + d·y + ty,
 * which must be a similarity; or transformed copies when copy != 0. label (may be NULL) names the
 * undo step. Writes the transformed (or new) entity ids, in order.
 */
AC_API int32_t ac_edit_transform(ac_document* doc, const uint64_t* ids, size_t count, double a, double b, double c,
                                 double d, double tx, double ty, int32_t copy, const char* label, uint64_t* out_ids,
                                 size_t capacity, size_t* out_count);
/**
 * Cut away the piece of target under the pick, between its crossings with the cutting edges
 * (count 0: every drawing in model space on a visible layer). Writes what remains; 0 ids if the
 * whole entity went. A circle that's cut becomes an arc with a new id.
 */
AC_API int32_t ac_edit_trim(ac_document* doc, uint64_t target, const uint64_t* cutters, size_t count, double pick_x,
                            double pick_y, uint64_t* out_ids, size_t capacity, size_t* out_count);
/** Lengthen the end of target nearest the pick to the first boundary; *out_extended = 0 if none. */
AC_API int32_t ac_edit_extend(ac_document* doc, uint64_t target, const uint64_t* boundaries, size_t count,
                              double pick_x, double pick_y, int32_t* out_extended);
/**
 * A new entity offset from source by distance (> 0) towards the side point. A polyline's offset
 * can come apart into several entities: *out_id is the first.
 */
AC_API int32_t ac_edit_offset(ac_document* doc, uint64_t source, double distance, double side_x, double side_y,
                              uint64_t* out_id);
/**
 * Fillet two lines, arcs or circles (radius >= 0; 0 makes a sharp corner and *out_arc = 0). With
 * the same polyline twice: the corner between the two sides at the picks, which are next to each
 * other or have one side between them, which goes; *out_arc = 0.
 */
AC_API int32_t ac_edit_fillet(ac_document* doc, uint64_t a, double pick_ax, double pick_ay, uint64_t b, double pick_bx,
                              double pick_by, double radius, uint64_t* out_arc);
/** Rounds all sharp corners of a polyline (radius > 0). *out_rounded: how many; *out_left: how many
 * it is too large for, which stay. Fails if it fits nowhere. */
AC_API int32_t ac_edit_fillet_all(ac_document* doc, uint64_t polyline, double radius, size_t* out_rounded,
                                  size_t* out_left);
/**
 * Cut the corner of two lines, da away from it on a and db on b (>= 0; both 0 make a sharp corner and
 * *out_line = 0). With the same polyline twice: the corner between the two straight sides at the picks,
 * as ac_edit_fillet; *out_line = 0.
 */
AC_API int32_t ac_edit_chamfer(ac_document* doc, uint64_t a, double pick_ax, double pick_ay, uint64_t b, double pick_bx,
                               double pick_by, double da, double db, uint64_t* out_line);
/** Cuts all sharp corners between straight sides of a polyline, da before each and db after it. As ac_edit_fillet_all. */
AC_API int32_t ac_edit_chamfer_all(ac_document* doc, uint64_t polyline, double da, double db, size_t* out_cut,
                                   size_t* out_left);
/**
 * Take the piece between the places nearest to (ax, ay) and (bx, by) out of a curve. At one place: two
 * pieces, or a closed polyline opened there. A circle loses what is counter-clockwise from the first.
 * Writes min(*out_count, capacity) ids of what is left; there are at most two.
 */
AC_API int32_t ac_edit_break(ac_document* doc, uint64_t target, double ax, double ay, double bx, double by,
                             uint64_t* out_ids, size_t capacity, size_t* out_count);
/**
 * Join lines in line and arcs of one circle or ellipse, over gaps, or lines, arcs and open polylines
 * whose ends touch into polylines. Writes min(*out_count, capacity) ids of the joined objects, at most
 * count / 2 of them. *out_left: how many of ids were not joined. Fails if none could be.
 */
AC_API int32_t ac_edit_join(ac_document* doc, const uint64_t* ids, size_t count, uint64_t* out_ids, size_t capacity,
                            size_t* out_count, size_t* out_left);
/**
 * Copies by several maps at once, as ac_edit_transform with copy != 0 makes them. maps: six numbers each,
 * a b c d tx ty. At most 10,000 new objects. label: the undo step's; NULL for "Array".
 */
AC_API int32_t ac_edit_array(ac_document* doc, const uint64_t* ids, size_t count, const double* maps, size_t map_count,
                             const char* label, uint64_t* out_ids, size_t capacity, size_t* out_count);
/**
 * Give targets the look of source: layer, colour, line type and weight, and between objects of one type
 * what else says how they look. *out_changed: how many of them changed.
 */
AC_API int32_t ac_edit_match(ac_document* doc, uint64_t source, const uint64_t* targets, size_t count,
                             size_t* out_changed);
/** Break polylines into lines and arcs, and block inserts into what their block holds. Writes
 * min(*out_count, capacity) ids of the new entities. */
AC_API int32_t ac_edit_explode(ac_document* doc, const uint64_t* ids, size_t count, uint64_t* out_ids,
                               size_t capacity, size_t* out_count);
/**
 * What objects look like as lines, e.g. to show them under the pointer: polylines of x, y pairs, each ended
 * by a pair of NaNs. Without ids, everything drawn. Too much for a preview is shown as boxes. box: min x,
 * min y, max x, max y (NaN if nothing is drawn; may be NULL). Writes min(*out_count, capacity) doubles (xy
 * may be NULL); there are at most 50,000.
 */
AC_API int32_t ac_document_outline(ac_document* doc, const uint64_t* ids, size_t count, double* box, double* xy,
                                   size_t capacity, size_t* out_count);
/**
 * Copy (ADR-028): objects as a small document of their own, *out_clip, with all they need. Writes
 * min(*out_count, capacity) ids of those that are in it. *out_left: how many can't be copied. Release it
 * with ac_document_destroy. Fails if there would be nothing in it.
 */
AC_API int32_t ac_clip_copy(ac_document* doc, const uint64_t* ids, size_t count, ac_document** out_clip, uint64_t* out_ids,
                            size_t capacity, size_t* out_count, size_t* out_left);
/**
 * Paste: all of a clip, moved by (dx, dy), onto the drawing (space 0), a floor, a sheet or a sketch, in one
 * undo step. Writes min(*out_count, capacity) ids of the new objects. *out_left: how many can't be there.
 */
AC_API int32_t ac_clip_paste(ac_document* doc, const ac_document* clip, uint64_t space, double dx, double dy,
                             uint64_t* out_ids, size_t capacity, size_t* out_count, size_t* out_left);
/** Layers, blocks, dimension styles and fonts that nothing uses: min(*out_count, capacity) ids, ascending. */
AC_API int32_t ac_document_unused(ac_document* doc, uint64_t* out_ids, size_t capacity, size_t* out_count);
/** Remove those of them that are unused, blocks with what is in them. *out_count: how many went. What an
 * unused block needs stays if the block does. */
AC_API int32_t ac_edit_purge(ac_document* doc, const uint64_t* ids, size_t count, size_t* out_count);
/** Split the polyline segment nearest the pick there; *out_index is the new vertex. */
AC_API int32_t ac_edit_insert_vertex(ac_document* doc, uint64_t polyline, double pick_x, double pick_y,
                                     size_t* out_index);
/** Join the neighbours of a vertex with a straight segment. */
AC_API int32_t ac_edit_remove_vertex(ac_document* doc, uint64_t polyline, size_t index);

/* ---------------------------------------------------------------- hatches (M3) */
/*
 * pattern: "SOLID" (or NULL) or a name from ac_hatch_patterns, case ignored; scale and angle
 * (degrees) place the pattern. tolerance: how closely curves are followed (mm), e.g. half a pixel.
 */

/**
 * A hatch on the current layer filling the closed region around (x, y), bounded by the given
 * entities (count 0: every drawing in model space on a visible layer), with the shapes inside it as
 * islands. *out_id = 0 if no closed region surrounds the point.
 */
AC_API int32_t ac_edit_hatch_at(ac_document* doc, const uint64_t* boundaries, size_t count, double x, double y,
                                double tolerance, const char* pattern, double scale, double angle, uint64_t* out_id);
/**
 * A hatch inside the selected closed shapes (closed polylines, circles, whole ellipses and closed
 * splines), one boundary loop each: shapes inside others are islands. Fails for other entities.
 */
AC_API int32_t ac_edit_hatch_objects(ac_document* doc, const uint64_t* ids, size_t count, double tolerance,
                                     const char* pattern, double scale, double angle, uint64_t* out_id);
/**
 * The named hatch patterns, one per line, each followed by a tab and its suggested scale for a
 * millimetre drawing ("ANSI31\t20\n..."). Writes at most capacity bytes, NUL-terminated if room.
 */
AC_API int32_t ac_hatch_patterns(char* buf, size_t capacity, size_t* out_len);

/* ---------------------------------------------------------------- plan (M3) */
/**
 * The floors of the building (ADR-023) from the lowest to the highest, with the open transaction, as
 * JSON: [{"id": the level, or 0 for the ground floor, "name", "order": 0 for the ground floor,
 * "floor": mm above the ground floor, "height": mm to the floor above, "slab": mm, "below": whether
 * the plan shows the floor below it}]. Per the string-out convention.
 */
AC_API int32_t ac_plan_floors(const ac_document* doc, char* buf, size_t capacity, size_t* out_len);
/** A new level right above (above != 0) or right below floor `beside`, as high as that one. */
AC_API int32_t ac_plan_add_floor(ac_document* doc, const char* name, uint64_t beside, int32_t above, uint64_t* out_level);
#define AC_FLOOR_ROOMS    (1u << 0) /* the rooms' names */
#define AC_FLOOR_STAIRS   (1u << 1)
#define AC_FLOOR_DRAWING  (1u << 2) /* furniture, lines, text, dimensions and hatches */
#define AC_FLOOR_ROOFS_UP (1u << 3) /* its roofs move to the new floor */
/** A new level right above `floor` with its walls, their openings, columns, beams and slabs, and what
 * `with` (AC_FLOOR_* bits) adds. Constraints go with what they join. */
AC_API int32_t ac_plan_copy_floor(ac_document* doc, uint64_t floor, const char* name, uint32_t with, uint64_t* out_level);
/**
 * A stair on `floor` worked out, as JSON: {"rises", "rise": mm, "height": mm, "warning": why it isn't
 * comfortable, or "", "steps": [{"ring": [x0, y0, ...], "top": mm, "landing"}], "path": [x0, y0, ...]}.
 * options: {"id": a stair there} (its committed state), or a stair that isn't there yet by its
 * properties: {"kind", "position": [x, y], "rotation", "width", "going", "steps", "first", "turn",
 * "gap", "height"}, of which any can be left out. Per the string-out convention.
 */
AC_API int32_t ac_plan_stair(ac_document* doc, uint64_t floor, const char* options, char* buf, size_t capacity, size_t* out_len);
/**
 * A roof worked out from the committed state, as JSON: {"problem": why it is shown flat, or "",
 * "base": mm above its floor, "top": mm, "walls": [ring...], "eaves": [ring...], "folds": [[x0, y0,
 * x1, y1]...]}. walls: the outlines it stands on, whose edges `gables` counts if it has an outline of
 * its own. Per the string-out convention.
 */
AC_API int32_t ac_plan_roof(ac_document* doc, uint64_t roof, char* buf, size_t capacity, size_t* out_len);
/** Move a level `steps` up, or down if negative, among the floors. The ground floor can be passed. */
AC_API int32_t ac_plan_move_floor(ac_document* doc, uint64_t level, int32_t steps);

/**
 * One floor of the plan (a level, or 0 for the ground floor), built from the committed state (not
 * an open transaction), as JSON (areas in mm², lengths in mm):
 *   {"rows":[{"room":id,"name":s,"carpet":a,"built_up":a,"perimeter":l}], "carpet":a,
 *    "built_up":a, "floor_built_up":a, "rooms":[{"id":id,"space":i,"problem":s}],
 *    "spaces":[{"enclosed":b,"room":id,"carpet":a,"ring":[x0,y0,x1,y1,...]}]}
 * rows: the room schedule (rooms in document order with their names, then enclosed spaces
 * without a room, with room 0). rooms: every room object; space -1 and a problem when its
 * label isn't in a space of its own. spaces: enclosed spaces first, each ring anticlockwise.
 * Per the string-out convention.
 */
AC_API int32_t ac_plan_info(ac_document* doc, uint64_t floor, char* buf, size_t capacity, size_t* out_len);

/**
 * The automatic dimension drawn at (x, y), within `tolerance` mm of its line or text, as JSON;
 * empty text if there is none:
 *   {"index":i,"value":mm,"text":s,"rotation":deg,"from":k,"to":k}
 * from, to: what typing a length changes when that end moves. 0: nothing, 1: a wall moves, 2: a
 * door or window moves, 3: its width, 4: a wall's thickness. Built from the committed state.
 */
AC_API int32_t ac_plan_dimension_at(ac_document* doc, uint64_t floor, double x, double y, double tolerance, char* buf,
                                    size_t capacity, size_t* out_len);
/**
 * Gives automatic dimension `index` the length `value` (mm), in the open transaction. The end
 * that moves is the right or upper one or, with move_from != 0, the left or lower one. Walls keep
 * their directions, and openings their distance from the nearer end of their wall. Fails with the
 * reason if that can't be done.
 */
AC_API int32_t ac_edit_plan_dimension(ac_document* doc, uint64_t floor, int32_t index, double value, int32_t move_from);

/**
 * Plan to Draft: a new document with the committed state's plan objects as ordinary drawing
 * entities (lines, arcs, hatches, text, dimensions) on the A-WALL, A-DOOR, A-GLAZ... layers,
 * and everything else copied. It isn't dirty and has no history. *out_plan_objects (if not
 * null) is the number of plan objects converted. [any thread]
 */
AC_API int32_t ac_plan_as_drawing(ac_document* doc, ac_document** out, uint64_t* out_plan_objects);
/** A sketch as a new document, e.g. to export its outline as DXF: what is on it in its own coordinates,
 * without construction lines, dimensions and constraints. Fails if nothing is left. [any thread] */
AC_API int32_t ac_sketch_as_drawing(ac_document* doc, uint64_t sketch, ac_document** out);

/**
 * Linked drawings (M6b), in the open transaction. ac_plan_link makes `block` (0: a new one called
 * `name`) show what `from`, a document loaded from `path`, draws: its drawing and the ground floor
 * of its plan. The block's `source` is then "link:<path>" and its `stamp` the given checksum of the
 * file (ac_checksum). Every insert of the block shows the new content, and it can't be exploded.
 * AC_ERR_INVALID_ARGUMENT if nothing is drawn in `from`. ac_plan_unlink makes it a block like any
 * other.
 */
AC_API int32_t ac_plan_link(ac_document* doc, uint64_t block, const char* name, const char* path, const char* stamp,
                            const ac_document* from, uint64_t* out_block);
AC_API int32_t ac_plan_unlink(ac_document* doc, uint64_t block);
/** The SHA-256 checksum of `bytes`: 64 characters and a null into `buf`. */
AC_API int32_t ac_checksum(const uint8_t* bytes, size_t size, char* buf, size_t capacity);

/**
 * A dimension's text as drawn (the measured value in the document's units and precision, or its
 * override), and what it measures: mm, or degrees for an angular dimension (NaN if degenerate).
 * out_value may be null.
 */
AC_API int32_t ac_dimension_text(const ac_document* doc, uint64_t id, char* buf, size_t capacity, size_t* out_len,
                                 double* out_value);

/* ---------------------------------------------------------------- expressions (ADR-018) */

/* What a field holds (ac_expr_eval `expect`). */
enum {
  AC_EXPECT_ANY = 0,
  AC_EXPECT_NUMBER = 1, /* a plain number */
  AC_EXPECT_LENGTH = 2, /* mm; bare numbers are in the document's units */
  AC_EXPECT_ANGLE = 3   /* degrees */
};

/**
 * Evaluate text typed into a field: "1200/2 + 15", "4' 6-1/2\"", "2*wall_t". doc (may be NULL: mm
 * and no variables) gives the units and the variables. Writes the value (mm, degrees or the
 * number) and its dimension (length and angle exponents; NULL to skip). On an error returns
 * AC_ERR_INVALID_ARGUMENT with a message and, if out_error_pos isn't NULL, the byte offset of
 * the offending token. [any thread]
 */
AC_API int32_t ac_expr_eval(const ac_document* doc, const char* text, int32_t expect, double* out_value,
                            int32_t* out_length_dim, int32_t* out_angle_dim, int32_t* out_error_pos);
/** 1 if name can name a variable (an identifier that isn't a unit, constant or function). */
AC_API int32_t ac_expr_valid_variable_name(const char* name);

/* ---------------------------------------------------------------- .aiocad files
 * Synchronous and safe on any thread; the UI calls them through jobs (ac_job_*) so it never
 * blocks. Files are untrusted: malformed, damaged or newer files give AC_ERR_FORMAT with a
 * message for the user. */

/** Highest .aiocad schema this build reads and the one it writes. */
AC_API int32_t ac_file_schema_version(void);
/**
 * Crash-safe save to a local path: writes "<path>.tmp", flushes it, renames it over `path`.
 * After a crash the file holds the old or the new document, never a mix. Marks the document
 * saved (edits made while saving keep it dirty). AC_ERR_IO with the OS reason on failure.
 */
AC_API int32_t ac_document_save(ac_document* doc, const char* path);
AC_API int32_t ac_document_load(const char* path, ac_document** out);
AC_API int32_t ac_document_load_bytes(const uint8_t* data, size_t size, ac_document** out);

/** An immutable byte buffer owned by the core. */
typedef struct ac_bytes ac_bytes;
AC_API const uint8_t* ac_bytes_data(const ac_bytes* bytes);
AC_API size_t ac_bytes_size(const ac_bytes* bytes);
AC_API void ac_bytes_destroy(ac_bytes* bytes);
/**
 * The document as .aiocad bytes, for destinations that aren't paths (Android SAF, iOS document
 * URIs). Doesn't change the dirty state: once the bytes are safely written, pass
 * *out_save_token to ac_document_mark_saved.
 */
AC_API int32_t ac_document_serialize(ac_document* doc, ac_bytes** out, uint64_t* out_save_token);
AC_API void ac_document_mark_saved(ac_document* doc, uint64_t save_token);

/* ------------------------------------------------------------------ dragging
 * Moving geometry that has constraints (ac_document_is_constrained), as the pointer goes. Each
 * place is solved on a thread of the drag's own; places that newer ones overtake are skipped.
 * The document changes only when ac_drag_apply writes the result into a transaction.
 */

typedef struct ac_drag ac_drag;
/** A place was solved. Called on the drag's thread. `seq` is what ac_drag_move gave it. */
typedef void (*ac_drag_callback)(void* user_data, uint64_t seq);

/**
 * Start dragging a grip of an entity: a point as in anchors ("start", "centre", "v3"; "" for a
 * point), where "mid" of a line and "centre" of a curve move all of it; or "radius" of a circle or
 * arc. Curves in the outline are drawn to `tolerance` (mm). Returns at once: a grip that can't be
 * dragged is reported by ac_drag_status.
 */
AC_API int32_t ac_drag_begin(ac_document* doc, uint64_t id, const char* grip, double tolerance,
                             ac_drag_callback cb, void* user_data, ac_drag** out);
/** The pointer is at (x, y). */
AC_API int32_t ac_drag_move(ac_drag* drag, double x, double y, uint64_t* out_seq);
/** AC_OK, or why the drag doesn't work (ac_last_error has the message). */
AC_API int32_t ac_drag_status(ac_drag* drag);
/**
 * What moved, as solved last: polylines of x, y pairs, each ended by a pair of NaNs. Writes
 * min(count, capacity) doubles (may be NULL).
 */
AC_API int32_t ac_drag_outline(ac_drag* drag, double* xy, size_t capacity, size_t* out_count);
/**
 * Write the result solved last into the document's open transaction. *out_changed (may be NULL):
 * how many entities changed. AC_ERR_STATE if the document has changed since ac_drag_begin.
 */
AC_API int32_t ac_drag_apply(ac_drag* drag, size_t* out_changed);
/** End the drag. No callback comes after this returns. */
AC_API void ac_drag_end(ac_drag* drag);

/* ---------------------------------------------------------------- jobs (ADR-009)
 * Long operations run on the core's worker pool and never block the caller. The callback is
 * called exactly once, from a worker thread, when the job has finished: done, failed or
 * cancelled, with its final status. That also holds after ac_job_destroy, so keep user_data
 * valid until the callback. In the callback, only record the status or hand it to another
 * thread (Dart: NativeCallable.listener); don't call ac_job_wait on the same job there. */

typedef struct ac_job ac_job;
typedef void (*ac_job_callback)(void* user_data, int32_t status);

/** Crash-safe save of the committed state (see ac_document_save). Can be cancelled until the
 * file is written. */
AC_API int32_t ac_job_save(ac_document* doc, const char* path, ac_job_callback cb, void* user_data,
                           ac_job** out);
/** Load; on success take the document with ac_job_take_document. */
AC_API int32_t ac_job_load(const char* path, ac_job_callback cb, void* user_data, ac_job** out);
/** As ac_job_load, from bytes (copied, so the caller may free them at once). */
AC_API int32_t ac_job_load_bytes(const uint8_t* data, size_t size, ac_job_callback cb, void* user_data,
                                 ac_job** out);
/** ac_document_commit as a job, for edits with a lot of constrained geometry. Until it finishes,
 * reads see the document as it was and edits fail with AC_ERR_STATE. Cancelling discards the
 * edit. */
AC_API int32_t ac_job_commit(ac_document* doc, ac_job_callback cb, void* user_data, ac_job** out);
/**
 * Find the constraints that geometry nearly keeps: ends within `distance` (mm) touch, directions
 * within `angle` degrees are the same, and so on. `skip`: constraint kinds not to look for,
 * separated by spaces (may be NULL). The result (ac_job_report) has lines like
 * ac_document_suggest_rules. They can all be added together; that moves geometry a little.
 */
AC_API int32_t ac_job_infer_rules(ac_document* doc, const uint64_t* ids, size_t count, double distance, double angle,
                                  const char* skip, ac_job_callback cb, void* user_data, ac_job** out);
/**
 * The state of the constraints on a sketch, or of the drawing's (sketch 0). The report (ac_job_report) is JSON: "revision", "dof" (degrees of
 * freedom), "groups", "skipped" (groups too large to analyse), entity ids in "free", "full" (fully
 * constrained) and "conflict", constraint ids in "broken", "redundant" ([id, [ids that imply
 * it]]) and "glyphs" ([constraint, kind, x, y]; kind "driving" for a
 * driving dimension). Groups that haven't changed since the last call
 * aren't worked out again.
 */
AC_API int32_t ac_job_rule_state(ac_document* doc, uint64_t sketch, ac_job_callback cb, void* user_data, ac_job** out);
/** ac_document_serialize as a job; take the result with ac_job_take_bytes. */
AC_API int32_t ac_job_serialize(ac_document* doc, ac_job_callback cb, void* user_data, ac_job** out);

/**
 * Measures how long parts take on this device: rebuilds a part of 30 features, the same on every
 * device, a few times. The report (medians, ms): {"features": 30, "build": from nothing,
 * "change": after changing its walls, "triangles": n}. The job's document (ac_job_take_document) is
 * another part, of about 200,000 triangles, to orbit.
 */
AC_API int32_t ac_job_measure_speed(ac_job_callback cb, void* user_data, ac_job** out);

/**
 * DXF import (ADR-016): what AIO-CAD models becomes entities; some other entities are kept
 * unshown and written back on export; the rest is left out. Take the document with
 * ac_job_take_document and the report with ac_job_report:
 *   {"version":"AC1027","converted":n,"kept":{type:n},"left_out":{type:n},"notes":[...]}
 * Fails with AC_ERR_FORMAT for a file that isn't DXF. The progress jumps from 0 to 1, and a
 * cancel takes effect once reading has finished.
 */
AC_API int32_t ac_job_import_dxf(const char* path, ac_job_callback cb, void* user_data, ac_job** out);
/** As ac_job_import_dxf, from bytes (copied). */
AC_API int32_t ac_job_import_dxf_bytes(const uint8_t* data, size_t size, ac_job_callback cb, void* user_data,
                                       ac_job** out);
/**
 * Writes the committed state as DXF, replacing `path` atomically. `version` is "AC1032"
 * (R2018), "AC1027" (R2013; NULL or "" means this), "AC1024", "AC1021", "AC1018", "AC1015" or "AC1009" (R12).
 * Doesn't change the dirty state. The report (ac_job_report) says what was written and left out.
 * Sheets become layouts (R2000 or later). `title` is what "{document}" in a title block stands
 * for; NULL: "". With `pictures`, those the drawing shows are written beside `path` as files
 * named picture-<...>.png or .jpg; else they are left out.
 */
AC_API int32_t ac_job_export_dxf(ac_document* doc, const char* path, const char* version, const char* title,
                                 int32_t pictures, ac_job_callback cb, void* user_data, ac_job** out);
/**
 * DWG import through libdxfrw's DWG reader (ADR-005): R13-R2018 and the older formats it reads.
 * As ac_job_import_dxf, with the same report, except that nothing is kept unshown: what
 * AIO-CAD doesn't model is left out. Fails with AC_ERR_FORMAT for a file it can't read.
 */
AC_API int32_t ac_job_import_dwg(const char* path, ac_job_callback cb, void* user_data, ac_job** out);
/** As ac_job_import_dwg, from bytes (copied). */
AC_API int32_t ac_job_import_dwg_bytes(const uint8_t* data, size_t size, ac_job_callback cb, void* user_data,
                                       ac_job** out);
/* Another program's 3D file that was read (M7): what is in it, and putting that into documents. */
typedef struct ac_model ac_model;
/**
 * Reads a STEP, IGES, STL or OBJ file, or the parts of another document; `format` is "step", "iges",
 * "stl", "obj" or "aiocad". Give its `path`,
 * or a NULL path and its bytes (copied). `name` is the file's name, kept to show. Take the result
 * with ac_job_take_model; the report is ac_model_info's. AC_ERR_FORMAT, with a message to show, for a
 * file that is damaged, too large or has nothing in it.
 */
AC_API int32_t ac_job_read_model(const char* path, const uint8_t* data, size_t size, const char* format,
                                 const char* name, ac_job_callback cb, void* user_data, ac_job** out);
/** A finished read job's model; ownership passes to the caller. Once only. */
AC_API int32_t ac_job_take_model(ac_job* job, ac_model** out);
AC_API void ac_model_destroy(ac_model* model);
/**
 * As JSON: {"format", "mesh": it is one, not solids, "closed", "loose": surfaces left out because they
 * enclose nothing, "parts": [{"name", "colour": RRGGBBAA or 0, "damaged": it can't be used, "size":
 * [x, y, z], "volume", "faces": of a mesh its triangles}]}, in mm as the file or, for a mesh, in its
 * own unit.
 */
AC_API int32_t ac_model_info(const ac_model* model, char* buf, size_t capacity, size_t* out_len);
/**
 * Adds parts of a model as one edit: a body with an `imported` step for each solid, or a `mesh`. The
 * file goes into the document. `options` is JSON, all optional: {"parts": [which, from 0; default: all
 * that can be used], "scale": 1, "centre": over the origin, standing on the ground, "unnamed": "Part",
 * to name parts without a name}. Parts of another document come with all their steps, as they are. min(count, capacity) ids of the bodies or the mesh.
 */
AC_API int32_t ac_document_add_model(ac_document* doc, const ac_model* model, const char* options, const char* label,
                                     uint64_t* ids, size_t capacity, size_t* out_count);
/** A folder this process may write to, for files that exist only for a moment. Set it once, first. */
AC_API int32_t ac_set_scratch_dir(const char* path);

/**
 * Experimental: writes the committed state as DWG through libdxfrw's DWG writer, replacing
 * `path` atomically. `version` is "AC1032" (R2018), "AC1027" (R2013; NULL or "" means this),
 * "AC1024", "AC1021", "AC1018" or "AC1015" (R2000). The report is as for ac_job_export_dxf;
 * sheets are left out.
 */
AC_API int32_t ac_job_export_dwg(ac_document* doc, const char* path, const char* version, ac_job_callback cb,
                                 void* user_data, ac_job** out);
/** A finished DXF, DWG or PDF job's report as JSON (see ac_job_import_dxf and ac_pdf_layout), per
 * the string-out convention. AC_ERR_STATE while running or for other jobs; "" if the job failed. */
AC_API int32_t ac_job_report(const ac_job* job, char* buf, size_t capacity, size_t* out_len);

/* PDF export at scale (M3). `options` is JSON (NULL or "" for the defaults):
 *   {"paper":"A3", "landscape":true, "margin":10, "scale":100 (1:100; 0 fits the page),
 *    "window":[x0,y0,x1,y1] or null (the drawing's extents), "clip":false (true: print nothing
 *    outside the window), "centre":true, "monochrome":true,
 *    "title":"", "date":"", "schedule":true,
 *    "tiles":false (true: as many pages as the drawing needs at its scale, without the schedule),
 *    "page":0 (which of them the layout and the preview show),
 *    "format":"pdf" ("svg" or "png": one page), "dpi":300 (of a PNG)}
 * Paper: A0-A4, Letter, Legal, ANSI-B-ANSI-E, or "drawing": as large as the drawing at its scale and
 * the margin, without frame and title. A plan is plotted as its drawing (Plan to Draft),
 * with its room schedule beside it. The layout is JSON, paper mm:
 *   {"width","height","frame":[x0,y0,x1,y1],"strip":[..],"table":[..]|null,"area":[..],
 *    "scale":s,"model":[..]|null (the model mm the area shows),"empty":b,"cols":n,"rows":n,"page":n}
 */
/** The page layout for the committed state, per the string-out convention. [any thread] */
AC_API int32_t ac_pdf_layout(ac_document* doc, const char* options, char* buf, size_t capacity, size_t* out_len);
/** Writes the committed state as a PDF, SVG or PNG file, replacing `path` atomically. The report
 * (ac_job_report) is the layout. */
AC_API int32_t ac_job_export_pdf(ac_document* doc, const char* path, const char* options, ac_job_callback cb,
                                 void* user_data, ac_job** out);
/** Writes a PDF of sheets (ADR-022), a page each at true size. `options`: {"sheets":[ids] (none: all),
 * "monochrome":false, "title":"", "format":"pdf" ("svg" or "png": of one sheet), "dpi":300}. Waits for the solids. The report: {"pages":[{"sheet","name",
 * "width","height"}]}. */
AC_API int32_t ac_job_export_sheets_pdf(ac_document* doc, const char* path, const char* options, ac_job_callback cb,
                                        void* user_data, ac_job** out);
/** The page as a PNG `width_px` wide (64-4096), for the export preview: take it with
 * ac_job_take_bytes (save token 0); the report (ac_job_report) is the layout. */
AC_API int32_t ac_job_pdf_preview(ac_document* doc, const char* options, int32_t width_px, ac_job_callback cb,
                                  void* user_data, ac_job** out);

/**
 * The 256 px PNG thumbnail saved in a .aiocad file, reading only that member (for file lists).
 * Take it with ac_job_take_bytes (the save token is 0); it is empty if the file has none.
 */
AC_API int32_t ac_job_thumbnail(const char* path, ac_job_callback cb, void* user_data, ac_job** out);

/** Pixels (RGBA8, top row first), which it takes out of `rgba`, as a PNG file: take that with
 * ac_job_take_bytes. */
AC_API int32_t ac_job_encode_png(ac_bytes* rgba, uint32_t width, uint32_t height, ac_job_callback cb, void* user_data,
                                 ac_job** out);
/**
 * Writes the solids to `path` (replaced atomically), once they are up to date. `options` is JSON:
 * "format": "stl" (binary, mm), "step" (AP214, with names and colours), "iges" (mm, the same),
 * "gltf" (one .glb file: metres, y up, names and colours) or "obj" (a zip archive of an OBJ and its
 * MTL: mm, z up); "bodies": ids, or left out for all that show; "assembly": the one to write instead
 * (STEP and glTF keep its structure); "title": of the file. Without "bodies" and "assembly", glTF and
 * OBJ also have the plan's floors as they are in 3D. For STL, glTF and OBJ "deviation": the furthest a triangle is
 * from the surface in mm (0.05), and "angle": the largest turn between neighbours in degrees (15).
 * The report (ac_job_report): {"bodies": n, "bytes": n, "failed": [ids of steps that failed],
 * for STL, glTF and OBJ "triangles": n, and for STL "closed": whether it has no gaps}.
 */
AC_API int32_t ac_job_export_part(ac_document* doc, const char* path, const char* options, ac_job_callback cb,
                                  void* user_data, ac_job** out);
/**
 * Measures faces, edges and bodies of the solids, given as for a step's references (a body: kind
 * "body", no name). The report has those that apply: "length", "area", "volume" (sums, if all are of
 * one kind), "radius", "size": [x, y, z] of bodies; of two "distance" with "from" and "to",
 * "angle" in degrees, and "axes", between the axes or centres of round ones.
 */
AC_API int32_t ac_job_measure(ac_document* doc, const char* shapes, ac_job_callback cb, void* user_data, ac_job** out);
/** Fraction done, 0..1. [any thread] */
AC_API double ac_job_progress(const ac_job* job);
/** Ask the job to stop; it then finishes with AC_ERR_CANCELLED unless it was past the point of no
 * return (a save that is writing completes). [any thread] */
AC_API void ac_job_cancel(ac_job* job);
/** 1 once the job has finished and its callback has returned, else 0. */
AC_API int32_t ac_job_is_finished(const ac_job* job);
/** Block until finished (timeout_ms < 0: no limit). AC_OK when finished, AC_ERR_STATE on timeout. */
AC_API int32_t ac_job_wait(ac_job* job, int32_t timeout_ms);
/** The job's final status (AC_OK or an error) in *out_status. AC_ERR_STATE while still running. */
AC_API int32_t ac_job_status(const ac_job* job, int32_t* out_status);
/** The final error message ("" on success), per the string-out convention. */
AC_API int32_t ac_job_error(const ac_job* job, char* buf, size_t capacity, size_t* out_len);
/** A finished load job's document; ownership passes to the caller. Once only. */
AC_API int32_t ac_job_take_document(ac_job* job, ac_document** out);
/** A finished serialize job's bytes and save token (see ac_document_serialize). Once only. */
AC_API int32_t ac_job_take_bytes(ac_job* job, ac_bytes** out, uint64_t* out_save_token);
/** Release the handle. A running job is cancelled; its callback still fires. [any thread] */
AC_API void ac_job_destroy(ac_job* job);

/* ---------------------------------------------------------------- viewport */

typedef struct ac_viewport ac_viewport;

/* Rendering backends. Passed as int32_t (enum sizes are implementation-defined across FFI). */
enum {
  AC_BACKEND_DEFAULT = 0, /* platform default: GLES on Android, Metal on Apple, Vulkan elsewhere */
  AC_BACKEND_OPENGL = 1,
  AC_BACKEND_VULKAN = 2,
  AC_BACKEND_METAL = 3
};

/** swapchain_flags: native_window is a CVPixelBufferRef (iOS/macOS). */
#define AC_SWAPCHAIN_APPLE_CVPIXELBUFFER ((uint64_t)1 << 0)

/**
 * Called on the engine's render thread after a new frame is available:
 *  - window/pixel-buffer mode: the frame was presented to native_window;
 *  - offscreen mode: ac_viewport_copy_rgba() now returns the new frame.
 * Must not call back into the viewport synchronously except ac_viewport_copy_rgba().
 */
typedef void (*ac_frame_callback)(void* user_data, uint64_t frame_number);

typedef struct ac_viewport_desc {
  int32_t backend; /* AC_BACKEND_* */
  /** ANativeWindow* (Android), CVPixelBufferRef (Apple, with the flag below), or NULL for offscreen. */
  void* native_window;
  uint64_t swapchain_flags;
  uint32_t width;   /* pixels */
  uint32_t height;  /* pixels */
  ac_frame_callback on_frame; /* may be NULL */
  void* user_data;
} ac_viewport_desc;

/** Create a viewport with an empty scene (see ac_viewport_set_document). [any thread] */
AC_API int32_t ac_viewport_create(const ac_viewport_desc* desc, ac_viewport** out);
/** Destroy a viewport; blocks until the render thread has shut down. [any thread, not from on_frame] */
AC_API void ac_viewport_destroy(ac_viewport* vp);

/** Which backend was actually created (after fallbacks). [any thread] */
AC_API int32_t ac_viewport_backend(const ac_viewport* vp);

/** Replace the native window (e.g. Android surface recreated). NULL detaches. Blocks until done. [any thread] */
AC_API int32_t ac_viewport_set_native_window(ac_viewport* vp, void* native_window,
                                             uint64_t swapchain_flags, uint32_t width, uint32_t height);
/** Resize (offscreen mode, or window mode after the platform resized the surface). [any thread] */
AC_API int32_t ac_viewport_resize(ac_viewport* vp, uint32_t width, uint32_t height);

/**
 * Show a document: its drawing, plan, bodies and sketches. Bodies have their own or their layer's
 * colour and hide with their layer. Follows later edits, undo and redo by itself and frames the
 * scene once the first solids are in. The viewport keeps its own reference to the
 * document. doc = NULL clears the scene.
 */
AC_API int32_t ac_viewport_set_document(ac_viewport* vp, ac_document* doc);
/** Frame all visible items ("zoom to fit"). */
AC_API int32_t ac_viewport_fit_all(ac_viewport* vp);
/** Block until the viewport shows the document's current committed state (timeout_ms < 0: no
 * limit). AC_ERR_STATE on timeout; AC_OK at once with no document. Tests and screenshots. */
AC_API int32_t ac_viewport_wait_idle(ac_viewport* vp, int32_t timeout_ms);
/** Replace the scene with one box of the given size in mm (test scene; detaches any document). */
AC_API int32_t ac_viewport_set_box(ac_viewport* vp, double w, double h, double d);

/** Orbit the camera by yaw/pitch in degrees. Schedules a frame. [any thread] */
AC_API int32_t ac_viewport_orbit(ac_viewport* vp, float yaw_deg, float pitch_deg);
/** Multiply camera distance by factor (>1 zooms out). Schedules a frame. [any thread] */
AC_API int32_t ac_viewport_zoom(ac_viewport* vp, float factor);

/** Look from this direction and frame the scene. Degrees: yaw from +X anticlockwise, pitch up from
 * level (90: from above, with +Y up when yaw is -90). */
AC_API int32_t ac_viewport_look_from(ac_viewport* vp, double yaw_deg, double pitch_deg);
/** on != 0: solids fade, as they are out of date (see ac_part_busy). */
AC_API int32_t ac_viewport_set_dimmed(ac_viewport* vp, int32_t on);
/** Show what is drawn on a sketch in the 2D view instead of the drawing, with the solids as the
 * sketch finds them (without what comes after it) faded behind. ac_viewport_get_camera and
 * ac_viewport_pick_3d then go by the 2D view. 0: the drawing. */
AC_API int32_t ac_viewport_set_sketch(ac_viewport* vp, uint64_t sketch);
/** Show an assembly's parts in 3D instead of the bodies (0: the bodies). Faces that are picked are
 * then of its instances. */
AC_API int32_t ac_viewport_set_assembly(ac_viewport* vp, uint64_t assembly);
/** Show a sheet (ADR-022) in the 2D view instead of the drawing: x and y are then mm of its paper,
 * from the lower left corner, and lines are as wide as they are printed. Snapping to what a view of
 * the drawing shows gives that object's id. 0: the drawing. It ends a sketch, and a sketch ends it. */
AC_API int32_t ac_viewport_set_sheet(ac_viewport* vp, uint64_t sheet);
/** The floor (ADR-023) that the 2D view shows when it shows the drawing: a level, or 0 for the ground
 * floor. up_to != 0: the 3D view leaves out the floors above it. A walk starts on it. */
AC_API int32_t ac_viewport_set_floor(ac_viewport* vp, uint64_t level, int32_t up_to);
/** on != 0: the plan in 3D has each object in the colour it is drawn in, which is its layer's if it
 * has none itself. 0: in the colours of what things are made of; those with a colour of their own have
 * that, and a room's floor that of its finish. */
AC_API int32_t ac_viewport_set_plan_by_layer(ac_viewport* vp, int32_t on);
/** The view at a point of the sheet, the smallest where they overlap; *out = 0: none. */
AC_API int32_t ac_viewport_view_at(ac_viewport* vp, double x, double y, uint64_t* out);
/** The corner, edge or round face of a part that is drawn nearest to a point of the sheet, within
 * `tolerance` mm of paper, as JSON: {"view": id, "ref": as an item of ac_document_set_shapes,
 * "distance": mm of paper, "target": what can be measured of it, or null: {"kind": "point" | "line" |
 * "circle", "a": the point, start or centre, "b": the end, "radius": of a circle, or of the round face
 * the line is the axis of}, in the view's coordinates}; "null" if there is none. */
AC_API int32_t ac_viewport_shape_at(ac_viewport* vp, double x, double y, double tolerance, char* buf, size_t capacity,
                                    size_t* out_len);
/** Where the points of a dimension, leader or centre mark of the shown sheet are drawn now, on paper:
 * what is attached to a part follows it. x and y of up to `capacity` points; *out_count = how many
 * there are (0: it isn't drawn). */
AC_API int32_t ac_viewport_drawn_points(ac_viewport* vp, uint64_t entity, double* xy, size_t capacity, size_t* out_count);

/** The 3D camera: a point p shows at width/2 + (p-eye).right / (p-eye).forward * pixels_per_unit,
 * height/2 - (p-eye).up / (p-eye).forward * pixels_per_unit. Device pixels from the top left.
 * `parallel` (a sketch's view): without the division. */
typedef struct ac_camera {
  double eye[3], forward[3], right[3], up[3];
  double pixels_per_unit;
  double width, height;
  uint32_t seq; /* changes whenever the camera does (wraps) */
  uint32_t parallel; /* 0 or 1 */
} ac_camera;
AC_API int32_t ac_viewport_get_camera(const ac_viewport* vp, ac_camera* out);

/**
 * What is at pixel (x, y) in 3D, as JSON: [{"ref": as in ac_document_set_shapes, "owner": body or
 * sketch, "point": [x, y, z], "pixels": beside it}], nearest first. Edges in sight within
 * `tolerance` pixels come first. Areas and curves of visible sketches are found too: a curve has
 * the kind "curve", of its entity, and the name "" or "s2" (a polyline's segment).
 */
AC_API int32_t ac_viewport_pick_3d(ac_viewport* vp, double x, double y, double tolerance, char* buf, size_t capacity,
                                   size_t* out_len);
/** Highlight faces, edges, areas, curves and whole bodies or sketches (kind "body" or "sketch") as
 * selected and under the pointer: JSON as in ac_document_set_shapes. NULL: none. They stay
 * highlighted when a rebuild changes them. */
AC_API int32_t ac_viewport_set_shapes(ac_viewport* vp, const char* selected, const char* hovered);

/* ---- Walking through the plan's 3D preview (M3). The walker is a 200 mm circle that slides
 * along walls and columns and passes through doorways, with the eye 1600 mm above the floor.
 * Needs a document (AC_ERR_STATE otherwise). [any thread] */
typedef struct ac_walk {
  int32_t active;           /* 1 while walking */
  double x, y, z;           /* the eye, mm */
  double yaw_deg;           /* the way it faces, from +X anticlockwise */
  double pitch_deg;         /* up from level, within ±80 */
} ac_walk;
/** Start walking: inside the largest room (else 3 m in front of the building), facing +Y. */
AC_API int32_t ac_viewport_walk_begin(ac_viewport* vp);
/** Move forward_mm ahead and right_mm to the right of the way the walker faces, then turn by
 * turn_deg (anticlockwise) and look up by look_deg. AC_ERR_STATE if not walking. */
AC_API int32_t ac_viewport_walk(ac_viewport* vp, double forward_mm, double right_mm, double turn_deg, double look_deg);
/** Stop walking: back to the orbit camera. */
AC_API int32_t ac_viewport_walk_end(ac_viewport* vp);
AC_API int32_t ac_viewport_get_walk(const ac_viewport* vp, ac_walk* out);

/* ---- 2D plan view (Draft mode, M2). World coordinates are mm; pixel coordinates are the frame's
 * device pixels with y down from the top-left corner. [any thread] */

/** on != 0: orthographic plan view with a grid; 0: the 3D orbit camera. Schedules a frame. */
AC_API int32_t ac_viewport_set_mode_2d(ac_viewport* vp, int32_t on);
/** Move the drawing with the pointer by (dx, dy) pixels; in 3D, the point the camera orbits. */
AC_API int32_t ac_viewport_pan(ac_viewport* vp, float dx_px, float dy_px);
/** Multiply mm per pixel by factor (>1 zooms out), keeping the point (px, py) still; in 3D, what is
 * there as far away as the point the camera orbits. */
AC_API int32_t ac_viewport_zoom_at(ac_viewport* vp, float factor, float px, float py);
/** 2D: show world point (cx, cy) at the frame's centre at mm_per_pixel. */
AC_API int32_t ac_viewport_set_view_2d(ac_viewport* vp, double cx, double cy, double mm_per_pixel);

typedef struct ac_view_2d {
  double cx, cy;        /* world point at the frame's centre */
  double mm_per_pixel;  /* world mm per device pixel */
  double grid_minor;    /* the grid's minor spacing in mm (major lines every 10) */
  uint32_t width, height;
  int32_t active;       /* 1 in 2D mode */
  uint32_t seq;         /* changes whenever the view does (wraps) */
} ac_view_2d;

/** The view as of the last camera change (it follows pan/zoom calls once their frame is drawn). */
AC_API int32_t ac_viewport_get_view_2d(const ac_viewport* vp, ac_view_2d* out);
AC_API int32_t ac_viewport_set_grid(ac_viewport* vp, int32_t on);
/** Device pixels per logical pixel: line widths scale with it (default 1). */
AC_API int32_t ac_viewport_set_pixel_ratio(ac_viewport* vp, float ratio);

/**
 * The document entity drawn nearest to (x, y) within tolerance (world mm); *out_id = 0 if none.
 * Entities on hidden or locked layers are skipped. Needs a document (ac_viewport_set_document);
 * reflects what is drawn (see ac_viewport_wait_idle).
 */
AC_API int32_t ac_viewport_pick(ac_viewport* vp, double x, double y, double tolerance, uint64_t* out_id);
/** Window (crossing = 0: entirely inside) or crossing selection; ascending ids, min(count, capacity)
 * written to out_ids (may be NULL), *out_count = the count. */
AC_API int32_t ac_viewport_pick_box(ac_viewport* vp, double x0, double y0, double x1, double y1,
                                    int32_t crossing, uint64_t* out_ids, size_t capacity, size_t* out_count);
/* Object snap kinds (bit flags for ac_viewport_snap). */
#define AC_SNAP_ENDPOINT      (1u << 0)
#define AC_SNAP_MIDPOINT      (1u << 1)
#define AC_SNAP_CENTRE        (1u << 2)
#define AC_SNAP_QUADRANT      (1u << 3)
#define AC_SNAP_INTERSECTION  (1u << 4)
#define AC_SNAP_PERPENDICULAR (1u << 5)
#define AC_SNAP_TANGENT       (1u << 6)
#define AC_SNAP_INSERTION     (1u << 7)  /* text and insert positions */
#define AC_SNAP_NODE          (1u << 8)  /* point entities */
#define AC_SNAP_NEAREST       (1u << 9)
#define AC_SNAP_GRID          (1u << 10)

typedef struct ac_snap {
  double x, y;     /* the snapped point; the cursor when kind is 0 */
  uint32_t kind;   /* one AC_SNAP_* bit, 0: none */
  uint32_t reserved;
  uint64_t id;     /* the entity snapped to (0 for grid or none) */
  uint64_t id2;    /* intersections: the other entity */
} ac_snap;

/**
 * The object snap at cursor (x, y) within aperture (world mm) among the enabled kinds: the
 * closest specific snap (a centre also while the cursor is on its circle or arc), else the
 * nearest point on a curve, else the grid point (spacing `grid` mm). Perpendicular and tangent
 * need the previous point: has_from != 0 and (from_x, from_y). Entities on hidden layers are
 * skipped; locked ones still snap. Showing a sketch, its origin is an endpoint of the sketch's.
 * Needs a document.
 */
AC_API int32_t ac_viewport_snap(ac_viewport* vp, double x, double y, double aperture, uint32_t kinds,
                                int32_t has_from, double from_x, double from_y, double grid, ac_snap* out);
/** Highlight entities as selected (replaces the previous selection; count 0 clears). */
AC_API int32_t ac_viewport_set_selection(ac_viewport* vp, const uint64_t* ids, size_t count);
/** Draw entities in other colours (0xRRGGBBAA; replaces the previous ones; count 0 clears). */
AC_API int32_t ac_viewport_set_tints(ac_viewport* vp, const uint64_t* ids, const uint32_t* colours, size_t count);
/** Highlight one entity under the pointer (0: none). */
AC_API int32_t ac_viewport_set_hover(ac_viewport* vp, uint64_t id);

/** Schedule a frame (no-op if one is pending). [any thread] */
AC_API int32_t ac_viewport_request_frame(ac_viewport* vp);
/** Render one frame and wait until it is available. For tests and first frames. [any thread] */
AC_API int32_t ac_viewport_render_sync(ac_viewport* vp);

/**
 * The view as it is now, tightly packed RGBA8, top row first, opaque. Blocks until it is rendered; works
 * in every mode. Destroy *out with ac_bytes_destroy. [any thread]
 */
AC_API int32_t ac_viewport_picture(ac_viewport* vp, ac_bytes** out, uint32_t* out_w, uint32_t* out_h);

/** Number of frames produced so far. [any thread] */
AC_API uint64_t ac_viewport_frame_count(const ac_viewport* vp);

/** Offscreen mode: size of the latest frame (0x0 if none yet). [any thread] */
AC_API int32_t ac_viewport_frame_size(ac_viewport* vp, uint32_t* out_w, uint32_t* out_h);

/**
 * Offscreen mode: copy the latest frame as tightly packed RGBA8, top row first.
 * dst_size must be >= width*height*4. Writes the frame size to out_w/out_h. [any thread]
 */
AC_API int32_t ac_viewport_copy_rgba(ac_viewport* vp, uint8_t* dst, size_t dst_size,
                                     uint32_t* out_w, uint32_t* out_h);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* AIOCAD_CORE_H */
