// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:math' as math;
import 'dart:typed_data';
import 'dart:ui' as ui;

/// A drawing keeps PNG and JPEG files as they are. Anything else the platform can show, such as an
/// iPhone's HEIC photos or a WebP file, becomes a PNG of at most [most] pixels a side. What it
/// can't read is returned unchanged: the engine then says so.
Future<Uint8List> pngOrJpeg(Uint8List bytes, {int most = 4096}) async {
  bool starts(List<int> magic) =>
      bytes.length > magic.length && Iterable<int>.generate(magic.length).every((i) => bytes[i] == magic[i]);
  if (starts(const [0x89, 0x50, 0x4E, 0x47]) || starts(const [0xFF, 0xD8])) return bytes;
  try {
    final buffer = await ui.ImmutableBuffer.fromUint8List(bytes);
    final codec = await ui.instantiateImageCodecWithSize(
      buffer,
      getTargetSize: (w, h) {
        final k = math.min(1, most / math.max(w, h));
        return ui.TargetImageSize(width: math.max(1, (w * k).round()), height: math.max(1, (h * k).round()));
      },
    );
    final image = (await codec.getNextFrame()).image;
    final png = await image.toByteData(format: ui.ImageByteFormat.png);
    image.dispose();
    codec.dispose();
    return png?.buffer.asUint8List() ?? bytes;
  } on Exception {
    return bytes;
  }
}
