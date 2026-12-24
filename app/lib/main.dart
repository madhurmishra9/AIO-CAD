// SPDX-License-Identifier: GPL-3.0-or-later
import 'dart:io';
import 'dart:ui' show PlatformDispatcher;

import 'package:aiocad_viewport/aiocad_viewport.dart' show AiocadCore;
import 'package:flutter/widgets.dart';

import 'src/app.dart';
import 'src/licences.dart';
import 'src/services/app_services.dart';
import 'src/version.dart';

export 'src/app.dart' show AiocadApp, AiocadAppState;

/// [args]: documents to open (desktop command line).
Future<void> main(List<String> args) async {
  WidgetsFlutterBinding.ensureInitialized();
  registerNativeLicences();
  final services = await AppServices.create();
  final core = services.core;
  services.log.start(
    'AIO-CAD $appVersion, ${Platform.operatingSystem} ${Platform.operatingSystemVersion}'
    '${core == null ? ', no engine: ${AiocadCore.loadError}' : ', OCCT ${core.occtVersion}, Filament ${core.rendererVersion}'}',
    core,
  );
  final present = FlutterError.onError;
  FlutterError.onError = (d) {
    services.log.error(d.exceptionAsString(), d.stack);
    present?.call(d);
  };
  PlatformDispatcher.instance.onError = (error, stack) {
    services.log.error(error, stack);
    return false; // and printed, as always
  };
  runApp(AiocadApp(services: services, initialPaths: args));
}
