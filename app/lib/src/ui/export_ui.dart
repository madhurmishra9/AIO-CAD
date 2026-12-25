// SPDX-License-Identifier: GPL-3.0-or-later
// Export…: what the document can be written as, and what each is for (M8).
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';

enum ExportFormat { pdf, svg, png, picture, dxf, dwg, step, iges, stl, gltf, obj }

/// Asks for one of the formats that fit what [s] holds and shows. [shows3d]: there is a 3D view.
Future<ExportFormat?> pickExportFormat(BuildContext context, DocumentSession s, {required bool shows3d}) {
  final solids = s.mode == WorkMode.part && (s.bodies.isNotEmpty || s.meshes.isNotEmpty);
  final page = s.mode.is2d || s.document.list('sheet').isNotEmpty; // a sketch isn't a drawing
  return showDialog<ExportFormat>(
    context: context,
    builder: (context) {
      final l = AppLocalizations.of(context);
      Widget heading(String text) => Padding(
        padding: const EdgeInsetsDirectional.fromSTEB(24, 12, 24, 4),
        child: Semantics(
          header: true,
          child: Text(
            text,
            style: Theme.of(context).textTheme.titleSmall?.copyWith(color: Theme.of(context).colorScheme.primary),
          ),
        ),
      );
      Widget format(ExportFormat f, String name, String use) => ListTile(
        key: Key('menu-export-${f.name}'),
        contentPadding: const EdgeInsets.symmetric(horizontal: 24),
        title: Text(name),
        subtitle: Text(use),
        onTap: () => Navigator.of(context).pop(f),
      );
      return SimpleDialog(
        key: const Key('exportFormats'),
        title: Text(l.exportTitle),
        contentPadding: const EdgeInsets.only(bottom: 16),
        children: [
          if (page || shows3d) heading(l.exportPictures),
          if (page) ...[
            format(ExportFormat.pdf, 'PDF', l.exportPdfUse),
            format(ExportFormat.svg, 'SVG', l.exportSvgUse),
            format(ExportFormat.png, 'PNG', l.exportPngUse),
          ],
          if (shows3d) format(ExportFormat.picture, l.exportPictureName, l.exportPictureUse),
          heading(l.exportDrawings),
          format(ExportFormat.dxf, 'DXF', l.exportDxfUse),
          format(ExportFormat.dwg, l.exportDwgName, l.exportDwgUse),
          if (solids || s.plans) heading(l.export3d),
          if (solids) ...[
            format(ExportFormat.step, 'STEP', l.exportStepUse),
            format(ExportFormat.iges, 'IGES', l.exportIgesUse),
            format(ExportFormat.stl, 'STL', l.exportStlUse),
          ],
          if (solids || s.plans) ...[
            format(ExportFormat.gltf, 'glTF', l.exportGltfUse),
            format(ExportFormat.obj, 'OBJ', l.exportObjUse),
          ],
        ],
      );
    },
  );
}
