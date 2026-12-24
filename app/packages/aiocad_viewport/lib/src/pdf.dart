// SPDX-License-Identifier: GPL-3.0-or-later
// PDF export at scale (M3): the sheet options, the page layout, the preview
// and the export.
import 'dart:convert';
import 'dart:ffi';
import 'dart:typed_data';

import 'package:ffi/ffi.dart';

import 'aiocad_core_bindings.g.dart';
import 'core.dart';
import 'document.dart';
import 'job.dart';

/// Paper sizes the core knows, in the order the export dialog offers them.
const pdfPapers = [
  'A4', 'A3', 'A2', 'A1', 'A0', 'Letter', 'Legal', //
  'ANSI-B', 'ANSI-C', 'ANSI-D', 'ANSI-E',
];

/// A rectangle in mm: (x0, y0) lower left, (x1, y1) upper right.
final class PdfBox {
  const PdfBox(this.x0, this.y0, this.x1, this.y1);
  final double x0, y0, x1, y1;
  double get width => x1 - x0;
  double get height => y1 - y0;

  static PdfBox? fromJson(Object? j) {
    if (j is! List) return null;
    final v = [for (final x in j) (x as num).toDouble()];
    return PdfBox(v[0], v[1], v[2], v[3]);
  }

  List<double> toJson() => [x0, y0, x1, y1];

  @override
  String toString() => 'PdfBox($x0, $y0, $x1, $y1)';
}

/// The sheet: paper, scale (0 fits the page), the window plotted, colours.
final class PdfOptions {
  const PdfOptions({
    this.paper = 'A3',
    this.landscape = true,
    this.margin = 10,
    this.scale = 100,
    this.window,
    this.clip = false,
    this.centre = true,
    this.monochrome = true,
    this.title = '',
    this.date = '',
    this.schedule = true,
    this.floor = 0,
  });
  final String paper;
  final bool landscape;
  final double margin; // mm
  final double scale; // 1:scale; 0 fits the drawing to the page
  final PdfBox? window; // model mm; null: the drawing's extents
  final bool clip; // nothing outside the window, even where the page has room
  final bool centre;
  final bool monochrome;
  final String title, date;
  final bool schedule; // a plan's room schedule beside the drawing
  final int floor; // a level, or 0 for the ground floor

  PdfOptions copyWith({
    String? paper,
    bool? landscape,
    double? margin,
    double? scale,
    PdfBox? Function()? window,
    bool? clip,
    bool? centre,
    bool? monochrome,
    String? title,
    String? date,
    bool? schedule,
    int? floor,
  }) =>
      PdfOptions(
        paper: paper ?? this.paper,
        landscape: landscape ?? this.landscape,
        margin: margin ?? this.margin,
        scale: scale ?? this.scale,
        window: window != null ? window() : this.window,
        clip: clip ?? this.clip,
        centre: centre ?? this.centre,
        monochrome: monochrome ?? this.monochrome,
        title: title ?? this.title,
        date: date ?? this.date,
        schedule: schedule ?? this.schedule,
        floor: floor ?? this.floor,
      );

  String toJson() => jsonEncode({
        'paper': paper,
        'landscape': landscape,
        'margin': margin,
        'scale': scale,
        'window': window?.toJson(),
        'clip': clip,
        'centre': centre,
        'monochrome': monochrome,
        'title': title,
        'date': date,
        'schedule': schedule,
        'floor': floor,
      });
}

/// Where things go on the page (paper mm), and the scale used.
final class PdfLayout {
  const PdfLayout({
    required this.width,
    required this.height,
    required this.frame,
    required this.strip,
    required this.table,
    required this.area,
    required this.scale,
    required this.model,
    required this.empty,
  });
  final double width, height;
  final PdfBox frame, strip, area;
  final PdfBox? table, model;
  final double scale;
  final bool empty;

  factory PdfLayout.fromJson(String s) {
    final j = jsonDecode(s) as Map<String, dynamic>;
    return PdfLayout(
      width: (j['width'] as num).toDouble(),
      height: (j['height'] as num).toDouble(),
      frame: PdfBox.fromJson(j['frame'])!,
      strip: PdfBox.fromJson(j['strip'])!,
      table: PdfBox.fromJson(j['table']),
      area: PdfBox.fromJson(j['area'])!,
      scale: (j['scale'] as num).toDouble(),
      model: PdfBox.fromJson(j['model']),
      empty: j['empty'] as bool,
    );
  }
}

/// The preview: the page as a PNG, and its layout.
typedef PdfPreview = ({Uint8List png, PdfLayout layout});

extension PdfExport on AiocadDocument {
  /// The page layout for the committed state. Throws [AiocadException] for
  /// options the core refuses (an unknown paper, a margin too wide...).
  PdfLayout pdfLayout(PdfOptions o) => using((arena) {
        final opts = o.toJson().toNativeUtf8(allocator: arena);
        return PdfLayout.fromJson(core.readString(
            (b, c, l) => core.raw.ac_pdf_layout(handle, opts.cast(), b, c, l)));
      });

  /// Writes the PDF to a local path (replaced atomically).
  AiocadJob<PdfLayout> exportPdf(String path, PdfOptions o) {
    final cPath = path.toNativeUtf8();
    final opts = o.toJson().toNativeUtf8();
    try {
      return AiocadJob.start(
          core,
          (cb, out) => core.raw.ac_job_export_pdf(
              handle, cPath.cast(), opts.cast(), cb, nullptr, out),
          _layout);
    } finally {
      calloc.free(cPath);
      calloc.free(opts);
    }
  }

  /// Writes a PDF of [sheets] (all of them, if none are given), a page each at true size. How many
  /// pages it has.
  AiocadJob<int> exportSheetsPdf(String path,
          {List<int> sheets = const [], bool monochrome = false, String title = ''}) =>
      using((arena) {
        final cPath = path.toNativeUtf8(allocator: arena);
        final opts = jsonEncode({'sheets': sheets, 'monochrome': monochrome, 'title': title})
            .toNativeUtf8(allocator: arena);
        return AiocadJob.start(
            core,
            (cb, out) => core.raw.ac_job_export_sheets_pdf(handle, cPath.cast(), opts.cast(), cb, nullptr, out),
            (core, job) => (jsonDecode(core.readString((b, c, l) => core.raw.ac_job_report(job, b, c, l)))
                    as Map<String, dynamic>)['pages'].length as int);
      });

  /// The page as an image [widthPx] wide (64-4096).
  AiocadJob<PdfPreview> pdfPreview(PdfOptions o, int widthPx) {
    final opts = o.toJson().toNativeUtf8();
    try {
      return AiocadJob.start(
          core,
          (cb, out) => core.raw.ac_job_pdf_preview(
              handle, opts.cast(), widthPx, cb, nullptr, out), (core, job) {
        final layout = _layout(core, job);
        return using((arena) {
          final bytes = arena<Pointer<ac_bytes>>();
          final token = arena<Uint64>();
          core.check(core.raw.ac_job_take_bytes(job, bytes, token));
          try {
            final n = core.raw.ac_bytes_size(bytes.value);
            final data = core.raw.ac_bytes_data(bytes.value).asTypedList(n);
            return (png: Uint8List.fromList(data), layout: layout);
          } finally {
            core.raw.ac_bytes_destroy(bytes.value);
          }
        });
      });
    } finally {
      calloc.free(opts);
    }
  }

  static PdfLayout _layout(AiocadCore core, Pointer<ac_job> job) =>
      PdfLayout.fromJson(core.readString(
          (b, c, l) => core.raw.ac_job_report(job, b, c, l)));
}
