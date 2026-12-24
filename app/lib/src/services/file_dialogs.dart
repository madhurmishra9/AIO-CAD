// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:io';
import 'dart:typed_data';

import 'package:file_picker/file_picker.dart';
import 'package:path/path.dart' as p;

/// A document picked to open: a local path when the platform gives one (desktop), otherwise
/// the file's bytes (Android SAF, iOS document picker).
class PickedDocument {
  const PickedDocument({required this.name, this.path, this.bytes});
  final String name;
  final String? path;
  final Uint8List? bytes;
}

/// Platform file dialogs, injectable so tests and the integration test can run without them.
abstract class FileDialogs {
  /// Phones and tablets save into the app's own documents folder; files elsewhere are imported
  /// and exported as copies (docs/KNOWN_GAPS.md G20). Desktops save anywhere.
  bool get savesInAppStorage;

  /// Picks an AIO-CAD document, or a DXF, DWG or 3D file to open.
  Future<PickedDocument?> pickDocument();

  /// Picks a 3D file to import: STEP, IGES, STL or OBJ.
  Future<PickedDocument?> pickModel();

  /// Picks a picture.
  Future<PickedDocument?> pickPicture();

  /// Picks a TrueType or OpenType font, with its bytes.
  Future<PickedDocument?> pickFont();

  /// Desktop "Save as": asks where to save, writes [bytes] there and returns the path.
  Future<String?> saveAs(String suggestedName, Uint8List bytes);

  /// Mobile "Export a copy": hands [bytes] to the system's save dialog. False if cancelled.
  Future<bool> exportCopy(String suggestedName, Uint8List bytes);

  /// "Export as DXF" (and later formats): hands [bytes] to the system's save dialog with
  /// [fileName] (extension included) suggested. False if cancelled. [beside]: files it needs,
  /// written into the same folder; only where [exportsBeside].
  Future<bool> exportFile(String fileName, Uint8List bytes, {Map<String, Uint8List> beside = const {}});

  /// Whether the app may write more than the file the user chose: not on phones, nor in macOS's
  /// sandbox.
  bool get exportsBeside;
}

const aiocadExtension = 'aiocad';

const dxfExtension = 'dxf';

const dwgExtension = 'dwg';

/// 3D files of other programs, whose parts are imported ([ModelFile.formatOf]).
const modelExtensions = ['step', 'stp', 'iges', 'igs', 'stl', 'obj'];

bool isDxfName(String name) => p.extension(name).toLowerCase() == '.$dxfExtension';

bool isDwgName(String name) => p.extension(name).toLowerCase() == '.$dwgExtension';

/// A drawing from another program (DXF or DWG), which opens as a new, unsaved document.
bool isDrawingName(String name) => isDxfName(name) || isDwgName(name);

/// [name] with [extension] (no dot), replacing an .aiocad, .dxf or .dwg extension it already has.
String withExtension(String name, String extension) {
  final ext = p.extension(name).toLowerCase();
  final base = ext == '.$aiocadExtension' || ext == '.$dxfExtension' || ext == '.$dwgExtension'
      ? p.withoutExtension(name)
      : name;
  return '$base.$extension';
}

String withAiocadExtension(String name) =>
    p.extension(name).toLowerCase() == '.$aiocadExtension' ? name : '$name.$aiocadExtension';

class PlatformFileDialogs implements FileDialogs {
  const PlatformFileDialogs();

  bool get _mobile => Platform.isAndroid || Platform.isIOS;

  @override
  bool get savesInAppStorage => _mobile;

  @override
  Future<PickedDocument?> pickDocument() => _pick(const [aiocadExtension, dxfExtension, dwgExtension, ...modelExtensions]);

  @override
  Future<PickedDocument?> pickModel() => _pick(const [...modelExtensions, aiocadExtension]);

  Future<PickedDocument?> _pick(List<String> extensions) async {
    // Android and iOS don't know the .aiocad type and others, so filter after picking there.
    final files = await FilePicker.pickFiles(
      type: _mobile ? FileType.any : FileType.custom,
      allowedExtensions: _mobile ? null : extensions,
    );
    if (files.isEmpty) return null;
    final file = files.single;
    final path = file.path;
    if (!_mobile && path != null) return PickedDocument(name: file.name, path: path);
    return PickedDocument(name: file.name, bytes: await file.readAsBytes());
  }

  @override
  bool get exportsBeside => Platform.isLinux || Platform.isWindows;

  @override
  Future<PickedDocument?> pickPicture() async {
    // On a phone, from its photos.
    final files = await FilePicker.pickFiles(
      type: _mobile ? FileType.image : FileType.custom,
      allowedExtensions: _mobile ? null : const ['png', 'jpg', 'jpeg', 'webp', 'bmp', 'gif'],
    );
    if (files.isEmpty) return null;
    return PickedDocument(name: files.single.name, bytes: await files.single.readAsBytes());
  }

  @override
  Future<PickedDocument?> pickFont() async {
    final files = await FilePicker.pickFiles(
      type: _mobile ? FileType.any : FileType.custom,
      allowedExtensions: _mobile ? null : const ['ttf', 'otf', 'ttc'],
    );
    if (files.isEmpty) return null;
    return PickedDocument(name: files.single.name, bytes: await files.single.readAsBytes());
  }

  @override
  Future<String?> saveAs(String suggestedName, Uint8List bytes) async {
    final uri = await FilePicker.saveFile(fileName: withAiocadExtension(suggestedName), bytes: bytes);
    if (uri == null || uri.scheme != 'file') return null;
    return uri.toFilePath();
  }

  @override
  Future<bool> exportCopy(String suggestedName, Uint8List bytes) async {
    final uri = await FilePicker.saveFile(fileName: withAiocadExtension(suggestedName), bytes: bytes);
    return uri != null;
  }

  @override
  Future<bool> exportFile(String fileName, Uint8List bytes, {Map<String, Uint8List> beside = const {}}) async {
    final uri = await FilePicker.saveFile(fileName: fileName, bytes: bytes);
    if (uri != null && uri.scheme == 'file') {
      final dir = p.dirname(uri.toFilePath());
      for (final f in beside.entries) {
        await File(p.join(dir, f.key)).writeAsBytes(f.value, flush: true);
      }
    }
    return uri != null;
  }
}
