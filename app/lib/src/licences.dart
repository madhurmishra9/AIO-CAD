// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:flutter/foundation.dart';
import 'package:flutter/services.dart';

/// Adds the native components' licences to the licences page (Dart packages are added by
/// Flutter itself). The list matches third_party/LICENSES.md.
void registerNativeLicences() {
  LicenseRegistry.addLicense(() async* {
    Future<String> text(String name) => rootBundle.loadString('assets/licenses/$name');
    yield LicenseEntryWithLineBreaks(['AIO-CAD'], await text('aio-cad-gpl-3.0.txt'));
    yield LicenseEntryWithLineBreaks([
      'Open CASCADE Technology',
    ], '${await text('occt-lgpl-2.1.txt')}\n\n${await text('occt-exception.txt')}');
    yield LicenseEntryWithLineBreaks(['Filament'], await text('filament-apache-2.0.txt'));
    yield LicenseEntryWithLineBreaks(['LLVM libc++'], await text('llvm-libcxx.txt'));
    yield LicenseEntryWithLineBreaks(['miniz'], await text('miniz.txt'));
    yield LicenseEntryWithLineBreaks(['Clipper2'], await text('clipper2-bsl-1.0.txt'));
    yield LicenseEntryWithLineBreaks(['earcut.hpp'], await text('earcut-isc.txt'));
    yield LicenseEntryWithLineBreaks(['stb_image'], await text('stb-image.txt'));
    yield LicenseEntryWithLineBreaks(['nlohmann/json'], await text('nlohmann-json.txt'));
    yield LicenseEntryWithLineBreaks(['libdxfrw'], await text('libdxfrw.txt'));
    yield LicenseEntryWithLineBreaks(['PlaneGCS (FreeCAD)'], await text('planegcs-lgpl-2.1.txt'));
    yield LicenseEntryWithLineBreaks(['Eigen'], await text('eigen-mpl-2.0.txt'));
    yield LicenseEntryWithLineBreaks(['HarfBuzz'], await text('harfbuzz.txt'));
    yield LicenseEntryWithLineBreaks(['SheenBidi'], await text('sheenbidi-apache-2.0.txt'));
    yield LicenseEntryWithLineBreaks(['Noto fonts'], await text('noto-ofl-1.1.txt'));
    yield LicenseEntryWithLineBreaks(['LibreCAD fonts'], await text('librecad-fonts.txt'));
  });
}
