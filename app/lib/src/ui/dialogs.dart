// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:io';

import 'package:aiocad_viewport/aiocad_viewport.dart';
import 'package:material_ui/material_ui.dart';

import '../../l10n/app_localizations.dart';
import '../model/session.dart';
import '../model/units.dart';
import '../model/workspace.dart';

void showError(BuildContext context, Object error) {
  final message = error is AiocadCoreException ? error.message : '$error';
  ScaffoldMessenger.maybeOf(context)?.showSnackBar(SnackBar(content: Text(message)));
}

/// Asks for a short text (a name). Null if cancelled or empty.
Future<String?> askText(
  BuildContext context, {
  required String title,
  required String initial,
  required String action,
}) => showDialog<String>(
  context: context,
  builder: (_) => _AskTextDialog(title: title, initial: initial, action: action),
);

/// Owns its text controller: the dialog route still builds during its exit animation, after
/// showDialog's future has completed, so the caller can't dispose it.
class _AskTextDialog extends StatefulWidget {
  const _AskTextDialog({required this.title, required this.initial, required this.action});

  final String title;
  final String initial;
  final String action;

  @override
  State<_AskTextDialog> createState() => _AskTextDialogState();
}

class _AskTextDialogState extends State<_AskTextDialog> {
  late final _controller = TextEditingController(text: widget.initial)
    ..selection = TextSelection(baseOffset: 0, extentOffset: widget.initial.length);

  @override
  void dispose() {
    _controller.dispose();
    super.dispose();
  }

  void _submit() {
    final t = _controller.text.trim();
    Navigator.of(context).pop(t.isEmpty ? null : t);
  }

  @override
  Widget build(BuildContext context) {
    return AlertDialog(
      title: Text(widget.title),
      content: TextField(
        key: const Key('askText'),
        controller: _controller,
        autofocus: true,
        onSubmitted: (_) => _submit(),
      ),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(AppLocalizations.of(context).cancel)),
        FilledButton(key: const Key('askTextOk'), onPressed: _submit, child: Text(widget.action)),
      ],
    );
  }
}

Future<bool> confirm(
  BuildContext context, {
  required String title,
  required String message,
  required String action,
}) async {
  final ok = await showDialog<bool>(
    context: context,
    builder: (context) => AlertDialog(
      title: Text(title),
      content: Text(message),
      actions: [
        TextButton(onPressed: () => Navigator.of(context).pop(false), child: Text(AppLocalizations.of(context).cancel)),
        FilledButton(onPressed: () => Navigator.of(context).pop(true), child: Text(action)),
      ],
    ),
  );
  return ok ?? false;
}

/// Saves [s]: to its file, or (first save) where the user chooses. On phones and tablets,
/// documents go to the app's documents folder under a name the user picks. True if saved.
Future<bool> saveSession(BuildContext context, Workspace ws, DocumentSession s, {bool saveAs = false}) async {
  final l = AppLocalizations.of(context);
  try {
    if (s.path != null && !saveAs) {
      await ws.save(s, l.saving);
      return true;
    }
    if (!ws.services.dialogs.savesInAppStorage) return await ws.saveAs(s, l.saving);

    final name = await askText(context, title: l.saveTitle, initial: s.title, action: l.save);
    if (name == null || !context.mounted) return false;
    final path = ws.appStoragePath(name);
    if (path != s.path && File(path).existsSync()) {
      final replace = await confirm(context, title: l.replaceTitle, message: l.replaceMessage(name), action: l.replace);
      if (!replace || !context.mounted) return false;
    }
    await ws.save(s, l.saving, path: path);
    return true;
  } on Object catch (e) {
    if (context.mounted) showError(context, e);
    return false;
  }
}

/// Closes [s], asking first if it has unsaved changes. False if the user cancelled.
Future<bool> closeSession(BuildContext context, Workspace ws, DocumentSession s) async {
  if (s.isDirty) {
    final l = AppLocalizations.of(context);
    final choice = await showDialog<String>(
      context: context,
      builder: (context) => AlertDialog(
        title: Text(l.unsavedTitle(s.title)),
        content: Text(l.unsavedMessage),
        actions: [
          TextButton(onPressed: () => Navigator.of(context).pop('cancel'), child: Text(l.cancel)),
          TextButton(
            key: const Key('discardChanges'),
            onPressed: () => Navigator.of(context).pop('discard'),
            child: Text(l.dontSave),
          ),
          FilledButton(onPressed: () => Navigator.of(context).pop('save'), child: Text(l.save)),
        ],
      ),
    );
    if (choice == null || choice == 'cancel' || !context.mounted) return false;
    if (choice == 'save' && !await saveSession(context, ws, s)) return false;
  }
  await ws.close(s);
  return true;
}

/// Swatches for layer and box colours (RGBA). Free colour entry arrives with M2's styles.
const colourSwatches = [
  0x5B7FB5FF,
  0x2F6FB0FF,
  0x3F9C6BFF,
  0x7CB342FF,
  0xE0A526FF,
  0xE07B26FF,
  0xD9534FFF,
  0xB0479DFF,
  0x7A5CC2FF,
  0x8D6E63FF,
  0x9E9E9EFF,
  0x37474FFF,
];

Color colourOf(RgbaColour c) {
  final v = c.rgba;
  return Color.fromARGB(v & 0xFF, (v >> 24) & 0xFF, (v >> 16) & 0xFF, (v >> 8) & 0xFF);
}

/// Picks a colour; [allowByLayer] adds "By layer" (RgbaColour.byLayer). Null if cancelled.
Future<RgbaColour?> pickColour(BuildContext context, {required RgbaColour current, bool allowByLayer = false, String? byLayerLabel}) {
  final l = AppLocalizations.of(context);
  return showDialog<RgbaColour>(
    context: context,
    builder: (context) => AlertDialog(
      title: Text(l.colourTitle),
      content: Wrap(
        spacing: 8,
        runSpacing: 8,
        children: [
          if (allowByLayer)
            ChoiceChip(
              label: Text(byLayerLabel ?? l.byLayer),
              selected: current.isByLayer,
              onSelected: (_) => Navigator.of(context).pop(RgbaColour.byLayer),
            ),
          for (final v in colourSwatches)
            Semantics(
              button: true,
              selected: current.rgba == v,
              label: '#${v.toRadixString(16).padLeft(8, '0').substring(0, 6)}',
              child: InkWell(
                customBorder: const CircleBorder(),
                onTap: () => Navigator.of(context).pop(RgbaColour(v)),
                child: CircleAvatar(
                  radius: 18,
                  backgroundColor: colourOf(RgbaColour(v)),
                  child: current.rgba == v ? const Icon(Icons.check, color: Colors.white, size: 18) : null,
                ),
              ),
            ),
        ],
      ),
      actions: [TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel))],
    ),
  );
}

/// A StatefulBuilder that owns text controllers: they go when the dialog is gone, not when it
/// starts to close.
class _Owning extends StatefulWidget {
  const _Owning({required this.controllers, required this.builder});

  final List<TextEditingController> controllers;
  final StatefulWidgetBuilder builder;

  @override
  State<_Owning> createState() => _OwningState();
}

class _OwningState extends State<_Owning> {
  @override
  void dispose() {
    for (final c in widget.controllers) {
      c.dispose();
    }
    super.dispose();
  }

  @override
  Widget build(BuildContext context) => widget.builder(context, setState);
}

/// Asks for a text and its height (the Text tool). The height is an expression in the
/// document's units.
Future<({String text, double height})?> showTextDialog(BuildContext context, DocumentSession s, double height) {
  final l = AppLocalizations.of(context);
  final text = TextEditingController();
  final h = TextEditingController(text: formatLength(height, s.units));
  String? error;
  return showDialog<({String text, double height})>(
    context: context,
    builder: (context) => _Owning(
      controllers: [text, h],
      builder: (context, setState) {
        void done() {
          try {
            final v = AiocadCore.instance!.evaluate(h.text, document: s.document, expect: ExprExpect.length).value;
            if (!(v > 0)) throw const ExpressionError('the height must be more than zero', -1);
            Navigator.of(context).pop((text: text.text, height: v));
          } on ExpressionError catch (e) {
            setState(() => error = e.message);
          }
        }

        return AlertDialog(
          title: Text(l.textDialogTitle),
          content: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              TextField(
                key: const Key('textField'),
                controller: text,
                autofocus: true,
                minLines: 1,
                maxLines: 5,
                decoration: InputDecoration(labelText: l.textField),
              ),
              TextField(
                key: const Key('textHeight'),
                controller: h,
                decoration: InputDecoration(labelText: l.textHeight, errorText: error),
                onSubmitted: (_) => done(),
              ),
            ],
          ),
          actions: [
            TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
            FilledButton(key: const Key('textOk'), onPressed: done, child: Text(l.ok)),
          ],
        );
      },
    ),
  );
}

/// The Hatch tool's fill: solid or a pattern, with the pattern's scale and angle.
Future<HatchFill?> showHatchDialog(BuildContext context, HatchFill current) {
  final l = AppLocalizations.of(context);
  final patterns = AiocadCore.instance!.hatchPatterns();
  var pattern = current.pattern;
  final scale = TextEditingController(text: _plain(current.scale));
  final angle = TextEditingController(text: _plain(current.angle));
  String? error;
  return showDialog<HatchFill>(
    context: context,
    builder: (context) => _Owning(
      controllers: [scale, angle],
      builder: (context, setState) {
        void done() {
          final s = double.tryParse(scale.text.trim());
          final a = double.tryParse(angle.text.trim().replaceAll('°', ''));
          if (s == null || !(s > 0) || a == null) {
            setState(() => error = l.hatchScalePositive);
            return;
          }
          Navigator.of(context).pop(HatchFill(pattern: pattern, scale: s, angle: a));
        }

        return AlertDialog(
          title: Text(l.hatchDialogTitle),
          content: Column(
            mainAxisSize: MainAxisSize.min,
            children: [
              DropdownButtonFormField<String>(
                key: const Key('hatchPattern'),
                initialValue: pattern,
                decoration: InputDecoration(labelText: l.hatchPattern),
                items: [
                  DropdownMenuItem(value: 'SOLID', child: Text(l.hatchSolidOption)),
                  for (final p in patterns) DropdownMenuItem(value: p.name, child: Text(p.name)),
                ],
                onChanged: (v) => setState(() {
                  if (v == null) return;
                  pattern = v;
                  // A new pattern starts at the scale that suits it.
                  for (final p in patterns) {
                    if (p.name == v) scale.text = _plain(p.suggestedScale);
                  }
                }),
              ),
              if (pattern != 'SOLID') ...[
                TextField(
                  key: const Key('hatchScale'),
                  controller: scale,
                  keyboardType: const TextInputType.numberWithOptions(decimal: true),
                  decoration: InputDecoration(labelText: l.hatchScale, errorText: error),
                  onSubmitted: (_) => done(),
                ),
                TextField(
                  key: const Key('hatchAngle'),
                  controller: angle,
                  keyboardType: const TextInputType.numberWithOptions(decimal: true, signed: true),
                  decoration: InputDecoration(labelText: l.hatchAngle, suffixText: '°'),
                  onSubmitted: (_) => done(),
                ),
              ],
            ],
          ),
          actions: [
            TextButton(onPressed: () => Navigator.of(context).pop(), child: Text(l.cancel)),
            FilledButton(key: const Key('hatchOk'), onPressed: done, child: Text(l.ok)),
          ],
        );
      },
    ),
  );
}

String _plain(double v) => v.toStringAsFixed(6).replaceFirst(RegExp(r'\.?0+$'), '');
