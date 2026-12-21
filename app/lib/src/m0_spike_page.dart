import 'dart:async';

import 'package:material_ui/material_ui.dart';
import 'package:omnicad_viewport/omnicad_viewport.dart';

/// M0 feasibility page: engine versions, an OCCT kernel check and the Filament viewport.
/// Not a product screen; replaced by the real shell in M1.
class M0SpikePage extends StatefulWidget {
  const M0SpikePage({super.key, this.controller});

  final OmniViewportController? controller;

  @override
  State<M0SpikePage> createState() => _M0SpikePageState();
}

class _M0SpikePageState extends State<M0SpikePage> {
  late final OmniViewportController _viewport = widget.controller ?? OmniViewportController();
  Timer? _ticker;
  int _frames = 0;

  @override
  void initState() {
    super.initState();
    _ticker = Timer.periodic(const Duration(milliseconds: 500), (_) {
      final n = _viewport.frameCount;
      if (n != _frames && mounted) setState(() => _frames = n);
    });
  }

  @override
  void dispose() {
    _ticker?.cancel();
    if (widget.controller == null) _viewport.dispose();
    super.dispose();
  }

  String _frameSizeText() {
    final s = _viewport.frameSize;
    return s == null ? '' : ' · ${s.width.toInt()}×${s.height.toInt()} px';
  }

  String _engineSummary() {
    final core = OmniCore.instance;
    if (core == null) return 'Engine not available on this platform yet';
    try {
      final v = core.boxVolume(120, 80, 40);
      final (tris, segs) = core.boxMeshStats(40, 30, 20);
      return 'Engine ${core.version} · OCCT ${core.occtVersion} · Filament ${core.rendererVersion}\n'
          'Kernel check: 120×80×40 mm box = ${v.toStringAsFixed(0)} mm³ · mesh $tris triangles, $segs edges';
    } on OmniCoreException catch (e) {
      return 'Engine error: ${e.message}';
    }
  }

  @override
  Widget build(BuildContext context) {
    final theme = Theme.of(context);
    return Scaffold(
      appBar: AppBar(title: const Text('OmniCAD · M0 spike')),
      body: Column(
        crossAxisAlignment: CrossAxisAlignment.stretch,
        children: [
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 8, 16, 8),
            child: Text(_engineSummary(), key: const Key('engineInfo'), style: theme.textTheme.bodySmall),
          ),
          Expanded(
            child: ClipRect(child: OmniViewport(key: const Key('viewport'), controller: _viewport)),
          ),
          Padding(
            padding: const EdgeInsets.fromLTRB(16, 6, 16, 10),
            child: Text(
              _viewport.isReady
                  ? 'Backend ${_viewport.backendName} · frames $_frames${_frameSizeText()} · '
                      'drag to orbit, pinch or scroll to zoom'
                  : (_viewport.error ?? 'Starting viewport…'),
              key: const Key('viewportStatus'),
              style: theme.textTheme.bodySmall,
            ),
          ),
        ],
      ),
    );
  }
}
