// SPDX-License-Identifier: GPL-3.0-or-later
import 'package:material_ui/material_ui.dart';

import 'src/m0_spike_page.dart';

void main() => runApp(const AiocadApp());

/// M0 shell: a single page proving the engine, kernel and viewport work on this device.
class AiocadApp extends StatelessWidget {
  const AiocadApp({super.key, this.home});

  /// Overridable for tests.
  final Widget? home;

  @override
  Widget build(BuildContext context) {
    const seed = Color(0xFF2F6FB0);
    return MaterialApp(
      title: 'AIO-CAD',
      debugShowCheckedModeBanner: false,
      theme: ThemeData(colorSchemeSeed: seed, brightness: Brightness.light),
      darkTheme: ThemeData(colorSchemeSeed: seed, brightness: Brightness.dark),
      home: home ?? const M0SpikePage(),
    );
  }
}
