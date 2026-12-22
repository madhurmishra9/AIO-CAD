// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:flutter/widgets.dart';

import 'src/app.dart';
import 'src/licences.dart';
import 'src/services/app_services.dart';

export 'src/app.dart' show AiocadApp, AiocadAppState;

/// [args]: documents to open (desktop command line).
Future<void> main(List<String> args) async {
  WidgetsFlutterBinding.ensureInitialized();
  registerNativeLicences();
  final services = await AppServices.create();
  runApp(AiocadApp(services: services, initialPaths: args));
}
